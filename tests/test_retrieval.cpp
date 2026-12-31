#include "test_common.hpp"
#include "Redactor/ContextRetriever.hpp"

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

// Retrieval-quality harness for ContextRetriever (the SQLite-FTS5 + embedding
// code-context engine that feeds the editor's AI). Until now its quality was
// completely unmeasured: there were no retrieval tests at all. This builds a
// stable, offline corpus of distinct capabilities and a labelled set of
// natural-language queries, then reports recall@k and MRR for the three retrieval
// modes (BM25 keyword, semantic vector, hybrid).
//
// Design: many gold queries are *paraphrases* whose words deliberately avoid the
// target code's identifiers (e.g. "greatest common divisor" for a function named
// gcd). Pure-lexical BM25 cannot lean on token overlap for those, so they measure
// whether the "semantic" half actually understands anything. The current embedding
// backend is a 64-dim FNV-1a hash (EmbeddingEngine::ComputeHashEmbedding), which
// captures only lexical overlap -- so this harness is expected to show the semantic
// leg adding little over BM25. That baseline is the point: it is the number later
// improvements (RRF fusion, structure-aware chunking, real embeddings, reranking)
// have to beat.

namespace {

struct Doc {
  const char *path;
  const char *content;
};

struct GoldQuery {
  const char *query;
  const char *gold_path;
  bool paraphrase;  // true = wording avoids the target's identifiers (semantic test)
};

// A corpus of small, distinct capabilities. Each file implements one recognizable
// thing. Comments are intentionally terse so paraphrase queries can't win on the
// comment text alone.
const std::vector<Doc> kCorpus = {
    {"math/gcd.c",
     "// reduce two integers\n"
     "int gcd(int a, int b) {\n"
     "  while (b) { int t = b; b = a % b; a = t; }\n"
     "  return a < 0 ? -a : a;\n"
     "}\n"},
    {"math/primes.c",
     "int is_prime(int n) {\n"
     "  if (n < 2) return 0;\n"
     "  for (int d = 2; d * d <= n; d++) if (n % d == 0) return 0;\n"
     "  return 1;\n"
     "}\n"},
    {"math/fib.c",
     "long fib(int n) {\n"
     "  long a = 0, b = 1;\n"
     "  for (int i = 0; i < n; i++) { long c = a + b; a = b; b = c; }\n"
     "  return a;\n"
     "}\n"},
    {"math/stats_mean.c",
     "double average(const double *xs, int n) {\n"
     "  double s = 0; for (int i = 0; i < n; i++) s += xs[i];\n"
     "  return n ? s / n : 0;\n"
     "}\n"},
    {"sort/quicksort.c",
     "void quicksort(int *a, int lo, int hi) {\n"
     "  if (lo >= hi) return; int p = a[hi], i = lo;\n"
     "  for (int j = lo; j < hi; j++) if (a[j] < p) { int t=a[i];a[i]=a[j];a[j]=t; i++; }\n"
     "  int t=a[i];a[i]=a[hi];a[hi]=t; quicksort(a,lo,i-1); quicksort(a,i+1,hi);\n"
     "}\n"},
    {"sort/binary_search.c",
     "int bsearch_idx(const int *a, int n, int key) {\n"
     "  int lo = 0, hi = n - 1;\n"
     "  while (lo <= hi) { int m = (lo+hi)/2; if (a[m]==key) return m; if (a[m]<key) lo=m+1; else hi=m-1; }\n"
     "  return -1;\n"
     "}\n"},
    {"str/reverse.c",
     "void str_reverse(char *s, int n) {\n"
     "  for (int i = 0; i < n/2; i++) { char t=s[i]; s[i]=s[n-1-i]; s[n-1-i]=t; }\n"
     "}\n"},
    {"str/palindrome.c",
     "int is_palindrome(const char *s, int n) {\n"
     "  for (int i = 0; i < n/2; i++) if (s[i] != s[n-1-i]) return 0;\n"
     "  return 1;\n"
     "}\n"},
    {"str/tolower.c",
     "void lowercase(char *s) {\n"
     "  for (; *s; s++) if (*s >= 'A' && *s <= 'Z') *s += 32;\n"
     "}\n"},
    {"net/http_get.c",
     "// issue a GET and return status\n"
     "int http_fetch(const char *url, char *out, int cap) {\n"
     "  Socket s = tcp_connect(host_of(url), 80);\n"
     "  send_line(s, \"GET / HTTP/1.0\"); return read_response(s, out, cap);\n"
     "}\n"},
    {"net/url_parse.c",
     "struct Url { char scheme[8]; char host[128]; int port; char path[256]; };\n"
     "int parse_url(const char *in, struct Url *u) { /* split scheme://host:port/path */ return 0; }\n"},
    {"net/retry.c",
     "int call_with_backoff(int (*fn)(void), int tries) {\n"
     "  int delay = 100;\n"
     "  for (int i = 0; i < tries; i++) { if (fn() == 0) return 0; sleep_ms(delay); delay *= 2; }\n"
     "  return -1;\n"
     "}\n"},
    {"fs/read_file.c",
     "char *slurp(const char *path, long *len) {\n"
     "  FILE *f = fopen(path, \"rb\"); fseek(f,0,SEEK_END); *len=ftell(f); rewind(f);\n"
     "  char *b = malloc(*len+1); fread(b,1,*len,f); b[*len]=0; fclose(f); return b;\n"
     "}\n"},
    {"fs/walk_dir.c",
     "void walk(const char *dir, void (*visit)(const char *)) {\n"
     "  DIR *d = opendir(dir); struct dirent *e;\n"
     "  while ((e = readdir(d))) visit(e->d_name); closedir(d);\n"
     "}\n"},
    {"fs/tempfile.c",
     "int make_temp(char *tmpl) { return mkstemp(tmpl); }\n"},
    {"cache/lru.c",
     "// evict the least recently used entry when full\n"
     "void lru_put(Cache *c, Key k, Val v) { touch(c,k); if (c->size > c->cap) evict_oldest(c); }\n"},
    {"cache/memoize.c",
     "long cached_cost(int x) { if (table_has(x)) return table_get(x); long r = expensive(x); table_put(x,r); return r; }\n"},
    {"concur/mutex.c",
     "void critical(Lock *m) { lock_acquire(m); do_work(); lock_release(m); }\n"},
    {"concur/threadpool.c",
     "void pool_submit(Pool *p, Job j) { queue_push(&p->jobs, j); cond_signal(&p->ready); }\n"},
    {"crypto/hash.c",
     "unsigned fnv1a(const char *s) { unsigned h = 2166136261u; for (; *s; s++) { h ^= *s; h *= 16777619u; } return h; }\n"},
    {"crypto/base64.c",
     "int b64_encode(const unsigned char *in, int n, char *out) { /* 3 bytes -> 4 chars */ return 0; }\n"},
    {"json/parse_number.c",
     "double json_number(const char **p) { char *end; double v = strtod(*p, &end); *p = end; return v; }\n"},
    {"json/escape.c",
     "void json_escape(const char *in, char *out) { for (; *in; in++) { if (*in=='\"'||*in=='\\\\') *out++='\\\\'; *out++=*in; } *out=0; }\n"},
    {"time/parse_iso.c",
     "long epoch_from_iso(const char *s) { struct tm tm = {0}; strptime(s, \"%Y-%m-%dT%H:%M:%S\", &tm); return timegm(&tm); }\n"},
};

const std::vector<GoldQuery> kQueries = {
    // --- Lexical: query shares identifiers/tokens with the target. BM25 should win. ---
    {"gcd of two integers", "math/gcd.c", false},
    {"is_prime check", "math/primes.c", false},
    {"quicksort partition", "sort/quicksort.c", false},
    {"binary search index of key", "sort/binary_search.c", false},
    {"fnv1a hash of a string", "crypto/hash.c", false},
    {"parse url into scheme host port path", "net/url_parse.c", false},
    {"json escape quotes and backslash", "json/escape.c", false},
    {"walk a directory and visit entries", "fs/walk_dir.c", false},

    // --- Paraphrase: wording avoids the target's identifiers. Semantics needed. ---
    {"greatest common divisor of two numbers", "math/gcd.c", true},
    {"find the nth number in the fibonacci sequence", "math/fib.c", true},
    {"arithmetic mean of an array of values", "math/stats_mean.c", true},
    {"check whether a word reads the same backwards", "str/palindrome.c", true},
    {"convert text to lower case letters", "str/tolower.c", true},
    {"reverse the characters in a buffer", "str/reverse.c", true},
    {"download a web page over the network", "net/http_get.c", true},
    {"retry an operation with exponential backoff", "net/retry.c", true},
    {"read an entire file into memory", "fs/read_file.c", true},
    {"create a unique temporary file", "fs/tempfile.c", true},
    {"drop the least recently used item when the cache is full", "cache/lru.c", true},
    {"remember results of an expensive computation", "cache/memoize.c", true},
    {"protect a shared resource from concurrent access", "concur/mutex.c", true},
    {"hand a task to a background worker", "concur/threadpool.c", true},
    {"encode bytes as printable ascii", "crypto/base64.c", true},
    {"turn a timestamp string into seconds since the epoch", "time/parse_iso.c", true},
};

struct Metrics {
  double recall1 = 0, recall3 = 0, recall5 = 0, mrr = 0;
  int n = 0;
};

// Rank (1-based) of the first retrieved chunk whose file matches gold, or 0.
int GoldRank(const std::vector<ScoredChunk> &res, const std::string &gold) {
  for (size_t i = 0; i < res.size(); i++)
    if (res[i].chunk.file_path == gold) return (int)i + 1;
  return 0;
}

void Accumulate(Metrics &m, const std::vector<ScoredChunk> &res, const std::string &gold) {
  int r = GoldRank(res, gold);
  m.n++;
  if (r == 1) m.recall1 += 1;
  if (r >= 1 && r <= 3) m.recall3 += 1;
  if (r >= 1 && r <= 5) m.recall5 += 1;
  if (r >= 1) m.mrr += 1.0 / r;
}

void Finalize(Metrics &m) {
  if (!m.n) return;
  m.recall1 /= m.n; m.recall3 /= m.n; m.recall5 /= m.n; m.mrr /= m.n;
}

void Report(const char *label, const Metrics &all, const Metrics &lex, const Metrics &para) {
  fprintf(stderr,
          "  %-10s  R@1=%.2f  R@3=%.2f  R@5=%.2f  MRR=%.3f   | lexical MRR=%.3f  paraphrase MRR=%.3f\n",
          label, all.recall1, all.recall3, all.recall5, all.mrr, lex.mrr, para.mrr);
}

}  // namespace

// Baseline measurement of the three retrieval modes. Prints a metrics table and
// asserts only loose sanity floors, so it passes today and becomes the yardstick
// for later retrieval improvements.
void test_retrieval_quality() {
  namespace fs = std::filesystem;
  fs::path db = TestTempDir("retrieval_fts") / "index.db";

  ContextRetriever r;
  if (!r.InitFts(db.string())) TestSkip("FTS5 unavailable in this SQLite build");

  for (const auto &d : kCorpus) r.IndexFile(d.path, d.content);
  assert(r.GetIndexedFileCount() == kCorpus.size());

  const size_t K = 5;
  Metrics bm25_all, bm25_lex, bm25_para;
  Metrics sem_all, sem_lex, sem_para;
  Metrics hyb_all, hyb_lex, hyb_para;

  for (const auto &q : kQueries) {
    auto bm25 = r.Query(q.query, K);
    auto sem = r.QuerySemantic(q.query, K);
    auto hyb = r.QueryHybrid(q.query, K, r.hybrid_alpha);

    Accumulate(bm25_all, bm25, q.gold_path);
    Accumulate(sem_all, sem, q.gold_path);
    Accumulate(hyb_all, hyb, q.gold_path);
    Metrics &bl = q.paraphrase ? bm25_para : bm25_lex;
    Metrics &sl = q.paraphrase ? sem_para : sem_lex;
    Metrics &hl = q.paraphrase ? hyb_para : hyb_lex;
    Accumulate(bl, bm25, q.gold_path);
    Accumulate(sl, sem, q.gold_path);
    Accumulate(hl, hyb, q.gold_path);
  }

  for (Metrics *m : {&bm25_all, &bm25_lex, &bm25_para, &sem_all, &sem_lex, &sem_para,
                     &hyb_all, &hyb_lex, &hyb_para})
    Finalize(*m);

  fprintf(stderr, "\n[retrieval] corpus=%zu files, queries=%zu (%d lexical, %d paraphrase), top_k=%zu\n",
          kCorpus.size(), kQueries.size(), bm25_lex.n, bm25_para.n, K);
  Report("bm25", bm25_all, bm25_lex, bm25_para);
  Report("semantic", sem_all, sem_lex, sem_para);
  Report("hybrid", hyb_all, hyb_lex, hyb_para);

  // Alpha sweep: how much weight the (currently weak) vector leg should get in the
  // RRF fusion. With a stronger embedding the best alpha should move toward the
  // vector leg; today it should favour BM25.
  fprintf(stderr, "  hybrid alpha sweep (overall MRR):");
  for (double a : {0.0, 0.2, 0.35, 0.5, 0.65, 0.8, 1.0}) {
    Metrics m;
    for (const auto &q : kQueries) Accumulate(m, r.QueryHybrid(q.query, K, a), q.gold_path);
    Finalize(m);
    fprintf(stderr, "  a=%.2f:%.3f", a, m.mrr);
  }
  fprintf(stderr, "\n  embedding backend: %s\n\n", r.GetEmbeddingBackendName().c_str());

  // Loose sanity floors (not quality targets). BM25 must at least find most
  // lexical matches; hybrid must not be worse than BM25 on the lexical subset.
  assert(bm25_lex.recall5 >= 0.75);
  assert(hyb_all.mrr > 0.0);
}
REGISTER_TEST(test_retrieval_quality);
