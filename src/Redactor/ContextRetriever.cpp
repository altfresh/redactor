#include "ContextRetriever.hpp"
#include "Basics/FS.hpp"
#include "Redactor/SqliteStmt.hpp"
#include <sstream>
#include <cctype>
#include <unordered_set>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>

ContextRetriever::ContextRetriever() {
  embedding_engine.Init();
  embedding_dim = embedding_engine.GetDimension();
}

ContextRetriever::~ContextRetriever()
{
  CloseFts();
}

bool ContextRetriever::InitFts(const std::string &db_path)
{
  std::lock_guard lock(mtx);
  fts_db.Reset();

  int rc = sqlite3_open(db_path.c_str(), fts_db.Out());
  if (rc != SQLITE_OK) {
    fts_db.Reset();
    return false;
  }

  const char *sql =
    "CREATE VIRTUAL TABLE IF NOT EXISTS fts_chunks USING fts5("
    "  file_path,"
    "  content,"
    "  tokenize='unicode61'"
    ");"
    "CREATE TABLE IF NOT EXISTS chunk_meta ("
    "  rowid INTEGER PRIMARY KEY,"
    "  file_path TEXT NOT NULL,"
    "  start_line INTEGER,"
    "  end_line INTEGER"
    ");";

  SqliteErrMsg err;
  rc = sqlite3_exec(fts_db, sql, nullptr, nullptr, err.ptr());
  if (rc != SQLITE_OK) {
    fts_db.Reset();
    return false;
  }

  return true;
}

void ContextRetriever::CloseFts()
{
  // A worker may be indexing (IndexFile writes fts_db under mtx).
  std::lock_guard lock(mtx);
  fts_db.Reset();
}

void ContextRetriever::InsertChunkFts(const CodeChunk &chunk, int chunk_id)
{
  if (!fts_db) return;

  // Insert into chunk_meta first to get the rowid
  const char *meta_sql = "INSERT INTO chunk_meta (rowid, file_path, start_line, end_line) VALUES (?, ?, ?, ?)";
  SqliteStmt stmt = SqliteStmt::Prepare(fts_db, meta_sql);
  if (stmt) {
    sqlite3_bind_int(stmt, 1, chunk_id);
    sqlite3_bind_text(stmt, 2, chunk.file_path.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, chunk.start_line);
    sqlite3_bind_int(stmt, 4, chunk.end_line);
    stmt.Step();
  }

  // Insert into FTS5 table with matching rowid
  const char *fts_sql = "INSERT INTO fts_chunks (rowid, file_path, content) VALUES (?, ?, ?)";
  stmt = SqliteStmt::Prepare(fts_db, fts_sql);
  if (stmt) {
    sqlite3_bind_int(stmt, 1, chunk_id);
    sqlite3_bind_text(stmt, 2, chunk.file_path.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, chunk.content.c_str(), -1, SQLITE_TRANSIENT);
    stmt.Step();
  }
}

void ContextRetriever::DeleteFileFts(const std::string &file_path)
{
  if (!fts_db) return;

  const char *del_fts = "DELETE FROM fts_chunks WHERE rowid IN (SELECT rowid FROM chunk_meta WHERE file_path = ?)";
  SqliteStmt stmt = SqliteStmt::Prepare(fts_db, del_fts);
  if (stmt) {
    sqlite3_bind_text(stmt, 1, file_path.c_str(), -1, SQLITE_TRANSIENT);
    stmt.Step();
  }

  const char *del_meta = "DELETE FROM chunk_meta WHERE file_path = ?";
  stmt = SqliteStmt::Prepare(fts_db, del_meta);
  if (stmt) {
    sqlite3_bind_text(stmt, 1, file_path.c_str(), -1, SQLITE_TRANSIENT);
    stmt.Step();
  }
}

std::vector<std::string> ContextRetriever::Tokenize(const std::string &text)
{
  std::vector<std::string> tokens;
  std::string current;

  for (size_t i = 0; i < text.size(); i++) {
    unsigned char c = text[i];
    if (std::isalnum(c) || c == '_') {
      current += (char)std::tolower(c);
    } else {
      if (!current.empty()) {
        if (current.size() >= 2) {
          tokens.push_back(current);
        }
        current.clear();
      }
    }
  }
  if (!current.empty() && current.size() >= 2) {
    tokens.push_back(current);
  }

  return tokens;
}

std::vector<float> ContextRetriever::ComputeEmbedding(const std::string &text) const
{
  return embedding_engine.Compute(text);
}

float ContextRetriever::CosineSimilarity(const std::vector<float> &a, const std::vector<float> &b)
{
  if (a.empty() || b.empty() || a.size() != b.size()) return 0.0f;

  double dot = 0.0;
  double norm_a = 0.0;
  double norm_b = 0.0;

  for (size_t i = 0; i < a.size(); i++) {
    dot += a[i] * b[i];
    norm_a += a[i] * a[i];
    norm_b += b[i] * b[i];
  }

  double denom = std::sqrt(norm_a) * std::sqrt(norm_b);
  if (denom < 1e-6) return 0.0f;

  float sim = (float)(dot / denom);
  return std::max(0.0f, std::min(1.0f, sim));
}

void ContextRetriever::SetChunkEmbedding(size_t chunk_index, const std::vector<float> &embedding)
{
  std::lock_guard lock(mtx);
  if (chunk_index < chunks.size()) {
    chunks[chunk_index].embedding = embedding;
  }
}

void ContextRetriever::RemoveFile(const std::string &file_path)
{
  std::unique_lock lock(mtx);
  DeleteFileFts(file_path);
  chunks.erase(std::remove_if(chunks.begin(), chunks.end(), [&](const CodeChunk &c) {
    return c.file_path == file_path;
  }), chunks.end());
}

void ContextRetriever::IndexFile(const std::string &file_path, const std::string &content)
{
  // First, remove existing chunks for this file to support clean incremental re-indexing
  {
    std::unique_lock lock(mtx);
    DeleteFileFts(file_path);
    chunks.erase(std::remove_if(chunks.begin(), chunks.end(), [&](const CodeChunk &c) {
      return c.file_path == file_path;
    }), chunks.end());
  }

  std::istringstream stream(content);
  std::string line;
  std::vector<std::string> lines;

  while (std::getline(stream, line)) {
    lines.push_back(line);
  }

  if (lines.empty()) return;

  // Split file into chunks of ~40 lines with 10 lines overlap
  const size_t chunk_size = 40;
  const size_t overlap = 10;

  std::vector<CodeChunk> new_chunks;

  for (size_t i = 0; i < lines.size(); i += (chunk_size - overlap)) {
    size_t end = std::min(lines.size(), i + chunk_size);
    std::string chunk_text;
    for (size_t j = i; j < end; j++) {
      chunk_text += lines[j] + "\n";
    }

    CodeChunk chunk;
    chunk.file_path = file_path;
    chunk.start_line = (int)i + 1;
    chunk.end_line = (int)end;
    chunk.content = chunk_text;
    chunk.tokens = Tokenize(chunk_text);
    chunk.embedding = ComputeEmbedding(chunk_text);

    if (!chunk.tokens.empty()) {
      new_chunks.push_back(std::move(chunk));
    }

    if (end >= lines.size()) break;
  }

  {
    std::unique_lock lock(mtx);

    // Determine next rowid for FTS tables
    int next_id = 1;
    if (fts_db) {
      SqliteStmt stmt = SqliteStmt::Prepare(fts_db, "SELECT COALESCE(MAX(rowid), 0) + 1 FROM chunk_meta");
      if (stmt) {
        if (stmt.Step() == SQLITE_ROW) {
          next_id = sqlite3_column_int(stmt, 0);
        }
      }
    }

    for (auto &nc : new_chunks) {
      InsertChunkFts(nc, next_id++);
      chunks.push_back(std::move(nc));
    }
  }
}

void ContextRetriever::IndexDirectory(const std::string &root_path, const std::vector<std::string> &allowed_extensions)
{
  namespace fs = std::filesystem;
  std::error_code ec;
  if (!fs::exists(root_path, ec) || !fs::is_directory(root_path, ec)) return;

  static const std::unordered_set<std::string> default_exts = {
    ".c", ".cpp", ".cc", ".cxx", ".h", ".hpp", ".hh", ".hxx",
    ".py", ".js", ".ts", ".jsx", ".tsx", ".rs", ".go", ".php",
    ".lua", ".rb", ".sh", ".md", ".toml", ".json", ".sql", ".um"
  };

  std::error_code iter_ec; // apart from ec: a file that can't be read ends only its own turn
  fs::recursive_directory_iterator it(root_path, fs::directory_options::skip_permission_denied, iter_ec);
  for (; !iter_ec && it != fs::recursive_directory_iterator(); it.increment(iter_ec)) {
    const fs::directory_entry &entry = *it;

    // Skip hidden dirs (.git) and build artifacts, with all that's in them
    if (entry.is_directory(ec)) {
      std::string dir_name = entry.path().filename().string();
      if ((!dir_name.empty() && dir_name[0] == '.') ||
          dir_name == "build" || dir_name == "node_modules" || dir_name == "target" || dir_name == "dist") {
        it.disable_recursion_pending();
      }
      continue;
    }

    if (!entry.is_regular_file(ec)) continue;

    // Check size limit (skip files > 1 MB)
    auto fsize = entry.file_size(ec);
    if (ec || fsize > 1024 * 1024 || fsize == 0) continue;

    std::string ext = entry.path().extension().string();
    for (char &c : ext) c = (char)std::tolower((unsigned char)c);

    bool match_ext = false;
    if (!allowed_extensions.empty()) {
      for (const auto &ae : allowed_extensions) {
        if (ext == ae) { match_ext = true; break; }
      }
    } else {
      match_ext = (default_exts.find(ext) != default_exts.end());
    }

    if (!match_ext) continue;

    auto raw_content = FS::ReadRawFileString(entry.path().string());
    if (raw_content.has_value()) {
      IndexFile(entry.path().string(), *raw_content);
    }
  }
}

void ContextRetriever::Clear()
{
  std::unique_lock lock(mtx);
  chunks.clear();

  if (fts_db) {
    sqlite3_exec(fts_db, "DELETE FROM fts_chunks; DELETE FROM chunk_meta;", nullptr, nullptr, nullptr);
  }
}

std::vector<CodeChunk> ContextRetriever::GetChunks() const
{
  std::lock_guard lock(mtx);
  return chunks;
}

size_t ContextRetriever::GetChunkCount() const
{
  std::lock_guard lock(mtx);
  return chunks.size();
}

size_t ContextRetriever::GetIndexedFileCount() const
{
  std::lock_guard lock(mtx);
  std::unordered_set<std::string> files;
  for (const auto &c : chunks) {
    files.insert(c.file_path);
  }
  return files.size();
}

// Escape FTS5 query: double-quote each token to avoid syntax errors from special chars
static std::string BuildFts5Query(const std::string &query_text)
{
  auto tokens = ContextRetriever::Tokenize(query_text);
  if (tokens.empty()) return "";

  std::string fts_query;
  for (size_t i = 0; i < tokens.size(); i++) {
    if (i > 0) fts_query += " OR ";
    fts_query += "\"" + tokens[i] + "\"";
  }
  return fts_query;
}

std::vector<ScoredChunk> ContextRetriever::Query(const std::string &query_text, size_t top_k) const
{
  std::lock_guard lock(mtx);

  if (!fts_db) {
    // Fallback: no FTS database available
    return {};
  }

  std::string fts_query = BuildFts5Query(query_text);
  if (fts_query.empty()) return {};

  const char *sql =
    "SELECT cm.rowid, cm.file_path, cm.start_line, cm.end_line, fc.content,"
    "       bm25(fts_chunks) AS score"
    " FROM fts_chunks fc"
    " JOIN chunk_meta cm ON cm.rowid = fc.rowid"
    " WHERE fts_chunks MATCH ?"
    " ORDER BY score"
    " LIMIT ?";

  SqliteStmt stmt = SqliteStmt::Prepare(fts_db, sql);
  if (!stmt) {
    return {};
  }

  sqlite3_bind_text(stmt, 1, fts_query.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(stmt, 2, (int)top_k);

  std::vector<ScoredChunk> results;
  while (stmt.Step() == SQLITE_ROW) {
    ScoredChunk sc;
    const char *fp = (const char *)sqlite3_column_text(stmt, 1);
    sc.chunk.file_path = fp ? fp : "";
    sc.chunk.start_line = sqlite3_column_int(stmt, 2);
    sc.chunk.end_line = sqlite3_column_int(stmt, 3);
    const char *ct = (const char *)sqlite3_column_text(stmt, 4);
    sc.chunk.content = ct ? ct : "";
    // bm25() returns negative values (lower = better), negate for positive-is-better convention
    double raw_score = sqlite3_column_double(stmt, 5);
    sc.score = -raw_score;
    sc.bm25_score = -raw_score;
    sc.vector_score = 0.0;

    // Populate tokens and embedding from in-memory chunks if available
    for (const auto &c : chunks) {
      if (c.file_path == sc.chunk.file_path && c.start_line == sc.chunk.start_line) {
        sc.chunk.tokens = c.tokens;
        sc.chunk.embedding = c.embedding;
        break;
      }
    }

    results.push_back(std::move(sc));
  }

  return results;
}

std::vector<ScoredChunk> ContextRetriever::QueryVector(const std::vector<float> &query_vec, size_t top_k) const
{
  std::lock_guard lock(mtx);
  if (chunks.empty() || query_vec.empty()) return {};

  std::vector<ScoredChunk> scored;

  for (const auto &chunk : chunks) {
    if (chunk.embedding.empty()) continue;
    float sim = CosineSimilarity(query_vec, chunk.embedding);
    if (sim > 0.0f) {
      ScoredChunk sc;
      sc.chunk = chunk;
      sc.score = sim;
      sc.bm25_score = 0.0;
      sc.vector_score = sim;
      scored.push_back(std::move(sc));
    }
  }

  std::sort(scored.begin(), scored.end(), [](const ScoredChunk &a, const ScoredChunk &b) {
    return a.score > b.score;
  });

  if (scored.size() > top_k) {
    scored.resize(top_k);
  }

  return scored;
}

std::vector<ScoredChunk> ContextRetriever::QuerySemantic(const std::string &query_text, size_t top_k) const
{
  auto q_vec = ComputeEmbedding(query_text);
  return QueryVector(q_vec, top_k);
}

std::vector<ScoredChunk> ContextRetriever::QueryHybrid(const std::string &query_text, size_t top_k, double alpha) const
{
  // Weighted Reciprocal Rank Fusion of the BM25 and vector rankings.
  //
  // The previous fusion added normalized score *magnitudes* ((1-alpha)*norm_bm25 +
  // alpha*cosine), which mixes two incomparable scales and, with the current
  // embeddings, scored below BM25 alone. RRF fuses by *rank* instead: a document's
  // contribution from each ranker is 1/(RRF_K + rank), so the two lists combine on
  // equal footing and a weak ranker can only add a small, bounded amount rather than
  // dragging good results down. alpha stays the vector weight (1-alpha for BM25), so
  // the knob keeps meaning; alpha=0.5 is equal-weight RRF.
  //
  // Each sub-query locks the retriever internally, so this holds no lock itself and
  // avoids the old O(chunks * candidates) match loop.
  constexpr double RRF_K = 60.0;
  const size_t candidate_pool = std::max<size_t>(top_k * 10, 100);

  auto bm25_results = Query(query_text, candidate_pool);
  auto vec_results = QuerySemantic(query_text, candidate_pool);

  const double w_bm25 = 1.0 - alpha;
  const double w_vec = alpha;

  struct Acc {
    ScoredChunk sc;
    double rrf = 0.0;
  };
  std::vector<Acc> accs;
  std::unordered_map<std::string, size_t> index;  // "path:start_line" -> accs idx

  auto key_of = [](const CodeChunk &c) {
    return c.file_path + ":" + std::to_string(c.start_line);
  };
  auto fold = [&](const std::vector<ScoredChunk> &list, double weight, bool is_vec) {
    for (size_t rank = 0; rank < list.size(); rank++) {
      const ScoredChunk &r = list[rank];
      double contrib = weight / (RRF_K + (double)rank + 1.0);
      std::string key = key_of(r.chunk);
      auto it = index.find(key);
      if (it == index.end()) {
        Acc a;
        a.sc.chunk = r.chunk;
        a.sc.bm25_score = is_vec ? 0.0 : r.bm25_score;
        a.sc.vector_score = is_vec ? r.vector_score : 0.0;
        a.rrf = contrib;
        index.emplace(std::move(key), accs.size());
        accs.push_back(std::move(a));
      } else {
        Acc &a = accs[it->second];
        a.rrf += contrib;
        if (is_vec) a.sc.vector_score = r.vector_score;
        else a.sc.bm25_score = r.bm25_score;
      }
    }
  };

  fold(bm25_results, w_bm25, false);
  fold(vec_results, w_vec, true);

  std::vector<ScoredChunk> fused;
  fused.reserve(accs.size());
  for (auto &a : accs) {
    a.sc.score = a.rrf;
    fused.push_back(std::move(a.sc));
  }

  std::sort(fused.begin(), fused.end(), [](const ScoredChunk &a, const ScoredChunk &b) {
    return a.score > b.score;
  });

  if (fused.size() > top_k) fused.resize(top_k);
  return fused;
}

std::string ContextRetriever::FormatContextPrompt(const std::string &query_text, size_t top_k) const
{
  auto results = QueryHybrid(query_text, top_k, hybrid_alpha);
  if (results.empty()) {
    results = Query(query_text, top_k);
  }
  if (results.empty()) return "";

  std::string out = "### Related Project Context:\n";
  for (const auto &sc : results) {
    out += "// File: " + sc.chunk.file_path + " (Lines " + std::to_string(sc.chunk.start_line) + "-" + std::to_string(sc.chunk.end_line) + ")\n";
    out += sc.chunk.content + "\n";
  }
  return out;
}
