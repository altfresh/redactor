#pragma once

#include "TextEngine/Buffer.hpp"
#include "Redactor/ContextRetriever.hpp"
#include <string>
#include <vector>

enum class SearchKind {
  TEXT,
  SEMANTIC
};

struct SearchResult {
  std::string file;   // filename (or "" for current-file results)
  int line;           // 1-based line number
  int column;         // 0-based column
  std::string text;   // matching line text
};

struct SearchView {
  SearchKind kind = SearchKind::TEXT;
  std::string query;
  std::string path;           // empty = current file, else folder
  std::vector<SearchResult> results;
  std::vector<ScoredChunk> semantic_results;
  bool input_focused = false;
  bool path_focused = false;
  int selected_result = -1;

  // Pending navigation after file opens (cross-file search)
  bool pending_nav = false;
  int pending_line = 0;
  int pending_column = 0;
  std::string pending_query;

  void SearchInBuffer(Buffer &buffer);
  void SearchInPath();
  void Execute(Buffer *buffer);
  void ExecuteSemantic(const ContextRetriever &retriever);
};
