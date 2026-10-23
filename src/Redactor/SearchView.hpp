#pragma once

#include "TextEngine/Buffer.hpp"
#include "Redactor/ContextRetriever.hpp"
#include "Redactor/ReplaceInFiles.hpp"
#include "UI/TextInput.hpp"
#include <functional>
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

// The files a search over `dir` covers, in path order, depth first, handed to
// `visit` until it returns false (then this does too). Like `grep -r`:
// symlinks are not followed, and `.git` and `build*` directories are skipped.
bool WalkSearchableFiles(const std::string &dir, const std::function<bool(const std::string &path)> &visit);

struct SearchView {
  SearchKind kind = SearchKind::TEXT;
  TextInput query_input;
  TextInput path_input;       // empty buf = current file, else folder
  std::vector<SearchResult> results;
  std::vector<ScoredChunk> semantic_results;
  int selected_result = -1;

  // Pending navigation after file opens (cross-file search)
  bool pending_nav = false;
  int pending_line = 0;
  int pending_column = 0;
  std::string pending_query;

  // Replace in files (project search only): the replace field, the preview
  // of what the replacement would do while one is up, and how the last one went.
  TextInput replace_input;
  ReplacePlan replace_plan;
  bool previewing = false;
  std::string preview_query, preview_path;  // what the preview was made for
  std::string replace_status;

  // Plans replacing the query under the search path with the replace field,
  // for the user to look at. `open_text` gives the text of open editors.
  void PreviewReplace(const OpenTextFn &open_text);
  // Drops the preview, and with it whatever it would have done.
  void CancelPreview();
  // Applies the preview, then searches again.
  void ApplyReplace(const std::function<Editor *(const std::string &path)> &editor_for, Buffer *current);

  void SearchInBuffer(Buffer &buffer);
  void SearchInPath();
  void Execute(Buffer *buffer);
  void ExecuteSemantic(const ContextRetriever &retriever);
};
