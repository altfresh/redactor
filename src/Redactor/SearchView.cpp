#include "SearchView.hpp"
#include "Basics/FS.hpp"
#include <cstring>
#include <cstdio>
#include <cctype>
#include <algorithm>
#include <filesystem>

static std::string ToLower(std::string_view str) {
  std::string result(str);
  for (char &c : result) {
    c = (char)std::tolower((unsigned char)c);
  }
  return result;
}

SearchView::SearchView()
{
  link = RefCnt<SearchViewLink>::Make();
  link->view = this;
}

SearchView::~SearchView()
{
  link->view = nullptr;
  search_cancel.Cancel();
}

void SearchView::Supersede()
{
  search_generation++;
  search_cancel.Cancel();
  search_cancel = CancelToken();
  searching = false;
}

void SearchView::DeliverPathResults(U64 generation, std::vector<SearchResult> found, bool was_truncated)
{
  if (generation != search_generation) return;  // a newer query (or a clear) came since
  searching = false;
  results = std::move(found);
  truncated = was_truncated;
  selected_result = -1;
}

std::string SearchView::ResultsSummary() const
{
  if (searching) return "Searching...";
  std::string text = std::to_string(results.size()) + " results";
  if (results.size() > 100) text += " (showing 100)";
  if (truncated) text += " - truncated, narrow the query";
  return text;
}

void SearchView::SearchInBuffer(Buffer &buffer)
{
  Supersede();
  truncated = false;
  results.clear();
  if (query_input.buf.empty()) return;

  std::string lower_query = ToLower(query_input.buf);
  UZ query_len = query_input.buf.size();

  for (UZ i = 0; i < buffer.lines.size(); i++) {
    BufferLine &line = buffer.lines[i];
    UZ haystack_len = line.data.size();
    if (query_len > haystack_len) continue;

    std::string line_text(line.data, 0, line.data.size());
    std::string lower_line = ToLower(line_text);

    size_t pos = lower_line.find(lower_query);
    if (pos != std::string::npos) {
      results.push_back(SearchResult{
        "",
        (int)(i + 1),
        (int)pos,
        line_text,
      });
    }
  }
}

// One more than the cap is collected, so that hitting the cap exactly isn't
// taken for having cut matches off.
static constexpr size_t kSearchFetchLimit = kMaxPathSearchResults + 1;

// ASCII case-insensitive substring search. `lower_needle` must already be
// lowercase, so the haystack never has to be copied and lowercased.
static size_t FindCaseInsensitive(std::string_view haystack, std::string_view lower_needle)
{
  if (lower_needle.size() > haystack.size()) return std::string_view::npos;

  size_t last_start = haystack.size() - lower_needle.size();
  for (size_t i = 0; i <= last_start; i++) {
    size_t j = 0;
    while (j < lower_needle.size() &&
           std::tolower((unsigned char)haystack[i + j]) == (unsigned char)lower_needle[j]) {
      j++;
    }
    if (j == lower_needle.size()) return i;
  }
  return std::string_view::npos;
}

// Appends one SearchResult per line of `path` containing the query, stopping
// once `results` holds kSearchFetchLimit. Skips anything that isn't a
// regular file (a FIFO would block forever in fopen) and binary files.
static void SearchFileForQuery(const std::string &path, std::string_view lower_query, std::vector<SearchResult> &results)
{
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec)) return;

  FILE *file = fopen(path.c_str(), "rb");
  if (!file) return;

  // Same heuristic as `grep -I` and git: a NUL byte in the leading block
  // means the file is binary.
  char probe[8192];
  size_t probe_len = fread(probe, 1, sizeof(probe), file);
  if (memchr(probe, 0, probe_len)) {
    fclose(file);
    return;
  }
  rewind(file);

  int line_num = 0;
  auto match_line = [&](std::string &line) {
    line_num++;
    if (!line.empty() && line.back() == '\r') line.pop_back();

    size_t pos = FindCaseInsensitive(line, lower_query);
    if (pos != std::string_view::npos) {
      results.push_back(SearchResult{path, line_num, (int)pos, line});
    }
  };

  // Lines are assembled across chunk boundaries, so a line of any length
  // (minified JS, say) is matched whole instead of being split.
  std::string line;
  char chunk[16384];
  size_t n;
  while (results.size() < kSearchFetchLimit && (n = fread(chunk, 1, sizeof(chunk), file)) > 0) {
    size_t start = 0;
    while (start < n && results.size() < kSearchFetchLimit) {
      char *newline = (char *)memchr(chunk + start, '\n', n - start);
      if (!newline) {
        line.append(chunk + start, n - start);
        break;
      }
      size_t end = (size_t)(newline - chunk);
      line.append(chunk + start, end - start);
      match_line(line);
      line.clear();
      start = end + 1;
    }
  }
  if (!line.empty() && results.size() < kSearchFetchLimit) {
    match_line(line);
  }

  fclose(file);
}

bool WalkSearchableFiles(const std::string &dir, const std::function<bool(const std::string &path)> &visit)
{
  std::vector<FS::Entry> entries = FS::ListDir(dir);
  std::sort(entries.begin(), entries.end(), [](const FS::Entry &a, const FS::Entry &b) {
    return a.path < b.path;
  });

  for (const FS::Entry &entry : entries) {
    if (entry.is_symlink) continue;

    if (entry.is_dir) {
      std::string name = FS::GetFileName(entry.path);
      // Skip the build output dirs the project produces ("build" and the
      // "build-*" variants from .gitignore), not every name starting with
      // "build" (builder/, build_tools/, buildings/ hold real sources).
      if (name == ".git" || name == "build" || name.starts_with("build-")) continue;
      if (!WalkSearchableFiles(entry.path, visit)) return false;
    } else if (!visit(entry.path)) {
      return false;
    }
  }
  return true;
}

// The matches under `path` (a folder, or one file), at most kMaxPathSearchResults
// of them; true if there were more. Stops early once `cancel` is cancelled.
// Touches nothing but its arguments, so it can run on a worker.
static bool RunPathSearch(const std::string &path, std::string_view lower_query, const CancelToken &cancel,
                          std::vector<SearchResult> &results)
{
  if (FS::IsDir(path)) {
    WalkSearchableFiles(path, [&](const std::string &file) {
      if (cancel.IsCancelled() || results.size() >= kSearchFetchLimit) return false;
      SearchFileForQuery(file, lower_query, results);
      return true;
    });
  } else {
    SearchFileForQuery(path, lower_query, results);
  }
  if (results.size() <= kMaxPathSearchResults) return false;
  results.resize(kMaxPathSearchResults);
  return true;
}

void SearchView::SearchInPath()
{
  Supersede();
  results.clear();
  truncated = false;
  if (query_input.buf.empty() || path_input.buf.empty()) return;

  std::vector<SearchResult> found;
  truncated = RunPathSearch(path_input.buf, ToLower(query_input.buf), CancelToken(), found);
  results = std::move(found);
}

struct PathSearchOutcome
{
  std::vector<SearchResult> results;
  bool truncated = false;
};

void SearchView::StartPathSearch()
{
  if (!pool || query_input.buf.empty() || path_input.buf.empty()) {
    SearchInPath();  // nothing to wait for
    return;
  }

  Supersede();
  results.clear();
  truncated = false;
  searching = true;

  U64 generation = search_generation;
  CancelToken cancel = search_cancel;
  RefCnt<PathSearchOutcome> outcome = RefCnt<PathSearchOutcome>::Make();
  WeakRef<SearchViewLink> weak(link);
  std::string path = path_input.buf;
  std::string lower_query = ToLower(query_input.buf);
  pool->Enqueue(
    [outcome, path, lower_query, cancel]() { outcome->truncated = RunPathSearch(path, lower_query, cancel, outcome->results); },
    [weak, outcome, generation]() {
      RefCnt<SearchViewLink> alive = weak.Lock();
      if (alive && alive->view) alive->view->DeliverPathResults(generation, std::move(outcome->results), outcome->truncated);
    });
}

void SearchView::PreviewReplace(const OpenTextFn &open_text)
{
  CancelPreview();
  if (kind != SearchKind::TEXT || query_input.buf.empty() || path_input.buf.empty()) return;
  preview_query = query_input.buf;
  preview_path = path_input.buf;
  preview_replacement = replace_input.buf;

  if (!pool) {
    DeliverPreview(preview_generation, BuildReplacePlan(preview_path, preview_query, preview_replacement, open_text));
    return;
  }

  // The files are read on a worker; the plan is shown once it lands, unless
  // the preview was cancelled or asked for again meanwhile.
  preview_pending = true;
  U64 generation = preview_generation;
  RefCnt<ReplacePlan> outcome = RefCnt<ReplacePlan>::Make();
  WeakRef<SearchViewLink> weak(link);
  std::string path = preview_path, query = preview_query, replacement = preview_replacement;
  pool->Enqueue(
    [outcome, path, query, replacement, open_text]() { *outcome = BuildReplacePlan(path, query, replacement, open_text); },
    [weak, outcome, generation]() {
      RefCnt<SearchViewLink> alive = weak.Lock();
      if (alive && alive->view) alive->view->DeliverPreview(generation, std::move(*outcome));
    });
}

void SearchView::DeliverPreview(U64 generation, ReplacePlan plan)
{
  if (generation != preview_generation) return;
  preview_pending = false;
  if (plan.files.empty()) {
    replace_status = "Nothing to replace.";
    return;
  }
  replace_plan = std::move(plan);
  previewing = true;
}

void SearchView::CancelPreview()
{
  preview_generation++;
  preview_pending = false;
  previewing = false;
  replace_plan = {};
  replace_status.clear();
}

void SearchView::ApplyReplace(const std::function<Editor *(const std::string &path)> &editor_for, Buffer *current)
{
  if (!previewing) return;
  ReplaceOutcome outcome = ApplyReplacePlan(replace_plan, editor_for);
  previewing = false;
  replace_plan = {};

  auto plural = [](size_t n, const char *one, const char *many) { return std::to_string(n) + " " + (n == 1 ? one : many); };
  std::string status = "Replaced " + plural(outcome.matches, "match", "matches") + " in " + plural(outcome.files, "file", "files") + ".";
  if (!outcome.skipped.empty()) {
    status += " " + plural(outcome.skipped.size(), "file", "files") + " skipped: changed since the preview.";
  }
  Execute(current);       // the results as they are now
  replace_status = status;
}

void SearchView::Execute(Buffer *buffer)
{
  CancelPreview();
  if (!path_input.buf.empty()) {
    StartPathSearch();
  } else if (buffer) {
    SearchInBuffer(*buffer);
  }
  selected_result = -1;
}

void SearchView::ExecuteSemantic(const ContextRetriever &retriever)
{
  Supersede();
  truncated = false;
  results.clear();
  semantic_results.clear();
  if (query_input.buf.empty()) return;

  semantic_results = retriever.QueryHybrid(query_input.buf, 25, 0.6);
  for (const auto &sc : semantic_results) {
    // Extract first meaningful line
    std::string preview = sc.chunk.content;
    size_t first_non_empty = 0;
    while (first_non_empty < preview.size() && (preview[first_non_empty] == '\n' || preview[first_non_empty] == ' ')) {
      first_non_empty++;
    }
    size_t nl = preview.find('\n', first_non_empty);
    std::string line_snippet = (nl != std::string::npos) ? preview.substr(first_non_empty, nl - first_non_empty) : preview.substr(first_non_empty);
    if (line_snippet.size() > 80) {
      line_snippet = line_snippet.substr(0, 77) + "...";
    }

    int match_pct = std::min(99, std::max(10, (int)(sc.score * 100.0)));
    std::string display = "[" + std::to_string(match_pct) + "%] " + line_snippet;

    results.push_back(SearchResult{
      sc.chunk.file_path,
      sc.chunk.start_line,
      0,
      display
    });
  }
  selected_result = -1;
}

