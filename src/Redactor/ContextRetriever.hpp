#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <cmath>
#include <algorithm>

struct CodeChunk {
  std::string file_path;
  int start_line = 0;
  int end_line = 0;
  std::string content;
  std::vector<std::string> tokens;
};

struct ScoredChunk {
  CodeChunk chunk;
  double score = 0.0;
};

class ContextRetriever {
public:
  double k1 = 1.2;
  double b = 0.75;

  ContextRetriever();

  // Index a document/file content into chunks
  void IndexFile(const std::string &file_path, const std::string &content);
  void Clear();

  // Query relevant snippets using BM25 scoring
  std::vector<ScoredChunk> Query(const std::string &query_text, size_t top_k = 3) const;

  // Helper to format retrieved context into prompt preamble
  std::string FormatContextPrompt(const std::string &query_text, size_t top_k = 3) const;

  // Tokenization helper
  static std::vector<std::string> Tokenize(const std::string &text);

private:
  std::vector<CodeChunk> chunks;
  std::unordered_map<std::string, int> doc_freqs; // term -> number of chunks containing term
  double avg_doc_len = 0.0;

  void RecomputeStats();
};
