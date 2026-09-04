#include "ContextRetriever.hpp"
#include "Basics/FS.hpp"
#include "sqlite3.h"
#include <sstream>
#include <cctype>
#include <unordered_set>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>

ContextRetriever::ContextRetriever() = default;

ContextRetriever::~ContextRetriever()
{
  CloseFts();
}

bool ContextRetriever::InitFts(const std::string &db_path)
{
  CloseFts();

  int rc = sqlite3_open(db_path.c_str(), &fts_db);
  if (rc != SQLITE_OK) {
    if (fts_db) { sqlite3_close(fts_db); fts_db = nullptr; }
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

  char *err = nullptr;
  rc = sqlite3_exec(fts_db, sql, nullptr, nullptr, &err);
  if (rc != SQLITE_OK) {
    if (err) sqlite3_free(err);
    sqlite3_close(fts_db);
    fts_db = nullptr;
    return false;
  }

  return true;
}

void ContextRetriever::CloseFts()
{
  if (fts_db) {
    sqlite3_close(fts_db);
    fts_db = nullptr;
  }
}

void ContextRetriever::InsertChunkFts(const CodeChunk &chunk, int chunk_id)
{
  if (!fts_db) return;

  // Insert into chunk_meta first to get the rowid
  const char *meta_sql = "INSERT INTO chunk_meta (rowid, file_path, start_line, end_line) VALUES (?, ?, ?, ?)";
  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2(fts_db, meta_sql, -1, &stmt, nullptr) == SQLITE_OK) {
    sqlite3_bind_int(stmt, 1, chunk_id);
    sqlite3_bind_text(stmt, 2, chunk.file_path.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, chunk.start_line);
    sqlite3_bind_int(stmt, 4, chunk.end_line);
    sqlite3_step(stmt);
    sqlite3_finalize(stmt);
  }

  // Insert into FTS5 table with matching rowid
  const char *fts_sql = "INSERT INTO fts_chunks (rowid, file_path, content) VALUES (?, ?, ?)";
  stmt = nullptr;
  if (sqlite3_prepare_v2(fts_db, fts_sql, -1, &stmt, nullptr) == SQLITE_OK) {
    sqlite3_bind_int(stmt, 1, chunk_id);
    sqlite3_bind_text(stmt, 2, chunk.file_path.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, chunk.content.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_step(stmt);
    sqlite3_finalize(stmt);
  }
}

void ContextRetriever::DeleteFileFts(const std::string &file_path)
{
  if (!fts_db) return;

  const char *del_fts = "DELETE FROM fts_chunks WHERE rowid IN (SELECT rowid FROM chunk_meta WHERE file_path = ?)";
  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2(fts_db, del_fts, -1, &stmt, nullptr) == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, file_path.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_step(stmt);
    sqlite3_finalize(stmt);
  }

  const char *del_meta = "DELETE FROM chunk_meta WHERE file_path = ?";
  stmt = nullptr;
  if (sqlite3_prepare_v2(fts_db, del_meta, -1, &stmt, nullptr) == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, file_path.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_step(stmt);
    sqlite3_finalize(stmt);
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

static uint64_t Fnv1aHash(const std::string &s, uint64_t seed = 14695981039346656037ULL)
{
  uint64_t h = seed;
  for (unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ULL;
  }
  return h;
}

std::vector<float> ContextRetriever::ComputeEmbedding(const std::string &text) const
{
  if (embedding_dim == 0) return {};
  std::vector<float> vec(embedding_dim, 0.0f);

  auto tokens = Tokenize(text);
  if (tokens.empty()) return vec;

  for (const auto &token : tokens) {
    // 1. Whole token feature hashing
    uint64_t h = Fnv1aHash(token);
    size_t idx = h % embedding_dim;
    float sign = (h & 0x8000000000000000ULL) ? 1.0f : -1.0f;
    vec[idx] += sign * 1.5f;

    // 2. Subword n-grams (lengths 3 and 4) for morphological and prefix/suffix similarity
    if (token.size() >= 3) {
      for (size_t n = 3; n <= 4 && n <= token.size(); n++) {
        for (size_t i = 0; i + n <= token.size(); i++) {
          std::string sub = token.substr(i, n);
          uint64_t sub_h = Fnv1aHash(sub, 0xCBF29CE484222325ULL);
          size_t sub_idx = sub_h % embedding_dim;
          float sub_sign = (sub_h & 0x8000000000000000ULL) ? 1.0f : -1.0f;
          vec[sub_idx] += sub_sign * 0.5f;
        }
      }
    }
  }

  // L2 unit normalization
  double sum_sq = 0.0;
  for (float v : vec) sum_sq += v * v;
  float norm = (float)std::sqrt(sum_sq);
  if (norm > 1e-6f) {
    for (float &v : vec) v /= norm;
  }

  return vec;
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
      sqlite3_stmt *stmt = nullptr;
      if (sqlite3_prepare_v2(fts_db, "SELECT COALESCE(MAX(rowid), 0) + 1 FROM chunk_meta", -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
          next_id = sqlite3_column_int(stmt, 0);
        }
        sqlite3_finalize(stmt);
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

  for (const auto &entry : fs::recursive_directory_iterator(root_path, fs::directory_options::skip_permission_denied, ec)) {
    if (ec) break;

    // Skip hidden dirs and build artifacts
    if (entry.is_directory()) {
      std::string dir_name = entry.path().filename().string();
      if (!dir_name.empty() && dir_name[0] == '.') {
        // Skip hidden directories like .git
        continue;
      }
      if (dir_name == "build" || dir_name == "node_modules" || dir_name == "target" || dir_name == "dist") {
        continue;
      }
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

  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2(fts_db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return {};
  }

  sqlite3_bind_text(stmt, 1, fts_query.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_int(stmt, 2, (int)top_k);

  std::vector<ScoredChunk> results;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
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

  sqlite3_finalize(stmt);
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
  auto bm25_results = Query(query_text, 100);
  auto q_vec = ComputeEmbedding(query_text);

  std::lock_guard lock(mtx);
  if (chunks.empty()) return {};

  double max_bm25 = 0.0;
  for (const auto &r : bm25_results) {
    max_bm25 = std::max(max_bm25, r.bm25_score);
  }

  std::vector<ScoredChunk> hybrid_scored;

  for (const auto &chunk : chunks) {
    double bm25 = 0.0;
    for (const auto &r : bm25_results) {
      if (r.chunk.file_path == chunk.file_path && r.chunk.start_line == chunk.start_line) {
        bm25 = r.bm25_score;
        break;
      }
    }

    double norm_bm25 = (max_bm25 > 0.0) ? (bm25 / max_bm25) : 0.0;
    double vec_sim = !chunk.embedding.empty() ? CosineSimilarity(q_vec, chunk.embedding) : 0.0;

    double combined = (1.0 - alpha) * norm_bm25 + alpha * vec_sim;
    if (combined > 0.01) {
      ScoredChunk sc;
      sc.chunk = chunk;
      sc.score = combined;
      sc.bm25_score = bm25;
      sc.vector_score = vec_sim;
      hybrid_scored.push_back(std::move(sc));
    }
  }

  std::sort(hybrid_scored.begin(), hybrid_scored.end(), [](const ScoredChunk &a, const ScoredChunk &b) {
    return a.score > b.score;
  });

  if (hybrid_scored.size() > top_k) {
    hybrid_scored.resize(top_k);
  }

  return hybrid_scored;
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
