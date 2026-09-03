#include "ContextRetriever.hpp"
#include <sstream>
#include <cctype>
#include <unordered_set>

ContextRetriever::ContextRetriever() = default;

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

void ContextRetriever::IndexFile(const std::string &file_path, const std::string &content)
{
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

    if (!chunk.tokens.empty()) {
      chunks.push_back(std::move(chunk));
    }

    if (end >= lines.size()) break;
  }

  RecomputeStats();
}

void ContextRetriever::Clear()
{
  chunks.clear();
  doc_freqs.clear();
  avg_doc_len = 0.0;
}

void ContextRetriever::RecomputeStats()
{
  doc_freqs.clear();
  if (chunks.empty()) {
    avg_doc_len = 0.0;
    return;
  }

  size_t total_tokens = 0;
  for (const auto &chunk : chunks) {
    total_tokens += chunk.tokens.size();
    std::unordered_set<std::string> unique_terms(chunk.tokens.begin(), chunk.tokens.end());
    for (const auto &term : unique_terms) {
      doc_freqs[term]++;
    }
  }

  avg_doc_len = (double)total_tokens / (double)chunks.size();
}

std::vector<ScoredChunk> ContextRetriever::Query(const std::string &query_text, size_t top_k) const
{
  if (chunks.empty()) return {};

  auto query_tokens = Tokenize(query_text);
  if (query_tokens.empty()) return {};

  std::vector<ScoredChunk> scored;
  double N = (double)chunks.size();

  for (const auto &chunk : chunks) {
    // Count term frequencies in this chunk
    std::unordered_map<std::string, int> tf;
    for (const auto &t : chunk.tokens) {
      tf[t]++;
    }

    double doc_len = (double)chunk.tokens.size();
    double score = 0.0;

    for (const auto &q_term : query_tokens) {
      auto df_it = doc_freqs.find(q_term);
      if (df_it == doc_freqs.end()) continue;

      double n_q = (double)df_it->second;
      // Robertson-Sparck Jones IDF
      double idf = std::log((N - n_q + 0.5) / (n_q + 0.5) + 1.0);

      double term_freq = (double)tf[q_term];
      double num = term_freq * (k1 + 1.0);
      double denom = term_freq + k1 * (1.0 - b + b * (doc_len / (avg_doc_len > 0.0 ? avg_doc_len : 1.0)));

      score += idf * (num / denom);
    }

    if (score > 0.0) {
      scored.push_back({chunk, score});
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

std::string ContextRetriever::FormatContextPrompt(const std::string &query_text, size_t top_k) const
{
  auto results = Query(query_text, top_k);
  if (results.empty()) return "";

  std::string out = "### Related Project Context:\n";
  for (const auto &sc : results) {
    out += "// File: " + sc.chunk.file_path + " (Lines " + std::to_string(sc.chunk.start_line) + "-" + std::to_string(sc.chunk.end_line) + ")\n";
    out += sc.chunk.content + "\n";
  }
  return out;
}
