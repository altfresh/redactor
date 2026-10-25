#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <cmath>
#include <algorithm>
#include <mutex>
#include "EmbeddingEngine.hpp"
#include "Redactor/SqliteStmt.hpp"

struct CodeChunk {
  std::string file_path;
  int start_line = 0;
  int end_line = 0;
  std::string content;
  std::vector<std::string> tokens;
  std::vector<float> embedding;
};

struct ScoredChunk {
  CodeChunk chunk;
  double score = 0.0;
  double bm25_score = 0.0;
  double vector_score = 0.0;
};

class ContextRetriever {
public:
  size_t embedding_dim = 64;
  double hybrid_alpha = 0.5; // weight for vector similarity (1.0 - alpha for BM25)
  EmbeddingEngine embedding_engine;

  ContextRetriever();
  ~ContextRetriever();

  bool IsMlEmbeddingsActive() const { return embedding_engine.IsMlActive(); }
  std::string GetEmbeddingBackendName() const { return embedding_engine.GetBackendName(); }

  // FTS5 database lifecycle
  bool InitFts(const std::string &db_path);
  void CloseFts();

  // Index a document/file content into chunks (generates tokens and semantic embeddings)
  void IndexFile(const std::string &file_path, const std::string &content);
  void RemoveFile(const std::string &file_path);
  void IndexDirectory(const std::string &root_path, const std::vector<std::string> &allowed_extensions = {});
  void Clear();

  // BM25 keyword query (via FTS5)
  std::vector<ScoredChunk> Query(const std::string &query_text, size_t top_k = 3) const;

  // Semantic Vector nearest-neighbor query
  std::vector<ScoredChunk> QuerySemantic(const std::string &query_text, size_t top_k = 3) const;
  std::vector<ScoredChunk> QueryVector(const std::vector<float> &query_vec, size_t top_k = 3) const;

  // Hybrid search combining BM25 keyword scoring and Vector Cosine Similarity
  std::vector<ScoredChunk> QueryHybrid(const std::string &query_text, size_t top_k = 3, double alpha = 0.5) const;

  // Helper to format retrieved context into prompt preamble
  std::string FormatContextPrompt(const std::string &query_text, size_t top_k = 3) const;

  // Tokenization helper
  static std::vector<std::string> Tokenize(const std::string &text);

  // Embedding & vector utilities
  std::vector<float> ComputeEmbedding(const std::string &text) const;
  static float CosineSimilarity(const std::vector<float> &a, const std::vector<float> &b);

  // Accessors
  std::vector<CodeChunk> GetChunks() const;
  size_t GetChunkCount() const;
  size_t GetIndexedFileCount() const;
  void SetChunkEmbedding(size_t chunk_index, const std::vector<float> &embedding);

private:
  mutable std::mutex mtx;
  std::vector<CodeChunk> chunks;

  // FTS5 backing store
  SqliteDb fts_db;
  void InsertChunkFts(const CodeChunk &chunk, int chunk_id);
  void DeleteFileFts(const std::string &file_path);
};
