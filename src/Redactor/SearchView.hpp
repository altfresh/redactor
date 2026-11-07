#pragma once

#include "Basics/AsyncJobPool.hpp"
#include "Basics/MainInbox.hpp"
#include "Basics/RefCnt.hpp"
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

// How many results a folder search keeps; one more match than this means the
// results are truncated.
constexpr size_t kMaxPathSearchResults = 500;

// What a worker's completion finds of the SearchView: the view clears `view`
// when it goes, so a completion that lands after its window closed does nothing.
struct SearchViewLink {
  struct SearchView *view = nullptr;
};

struct SearchView {
  SearchKind kind = SearchKind::TEXT;

  // Where folder searches and replace previews run. Null (unit tests): inline,
  // on the calling thread. Set, the walk and the file reads happen on a
  // worker, and the outcome is delivered at the pool's MainInbox Drain.
  AsyncJobPool *pool = nullptr;

  SearchView();
  ~SearchView();
  SearchView(const SearchView &) = delete;
  SearchView &operator=(const SearchView &) = delete;

  // A folder search is running; `results` are the previous ones until it lands.
  bool searching = false;
  // The last folder search stopped at kMaxPathSearchResults: more matches exist.
  bool truncated = false;
  // Counts the queries made; a result for another generation than this is stale.
  U64 search_generation = 0;
  // Abandons the search in flight (a newer query, or the results cleared): its
  // outcome will be dropped, and its worker told to stop early. Main thread.
  void Supersede();
  // Main thread: a worker's outcome for `generation`; dropped unless it is current.
  void DeliverPathResults(U64 generation, std::vector<SearchResult> found, bool was_truncated);
  // "Searching...", or the count with its cap noted.
  std::string ResultsSummary() const;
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
  // A preview is being planned on the pool; what it is for is in preview_*.
  bool preview_pending = false;
  std::string preview_replacement;
  U64 preview_generation = 0;
  void DeliverPreview(U64 generation, ReplacePlan plan);

  // Plans replacing the query under the search path with the replace field,
  // for the user to look at. `open_text` gives the text of open editors; with
  // a pool it is called on a worker, so it must be safe off the main thread
  // (a snapshot taken beforehand, not the editors themselves).
  void PreviewReplace(const OpenTextFn &open_text);
  // Drops the preview, and with it whatever it would have done.
  void CancelPreview();
  // Applies the preview, then searches again.
  void ApplyReplace(const std::function<Editor *(const std::string &path)> &editor_for, Buffer *current);

  void SearchInBuffer(Buffer &buffer);
  // The folder (or file) search, run here and now.
  void SearchInPath();
  // The same on the pool when there is one (Execute uses this).
  void StartPathSearch();

private:
  CancelToken search_cancel;
  RefCnt<SearchViewLink> link;
  CancelToken preview_cancel;

public:
  void Execute(Buffer *buffer);
  void ExecuteSemantic(const ContextRetriever &retriever);
};
