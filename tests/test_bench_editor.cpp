#include "benchmark_runner.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/MergeConflict.hpp"
#include "TextEngine/ReviewHunks.hpp"
#include "Basics/StringSearch.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Services/LspService.hpp"
#include <cassert>
#include <string>

// Editor hot paths: what a keystroke, a conflict scan and a review diff cost
// on a file big enough to notice.

// `blocks` conflicts spread through about `lines` lines of code.
static std::string _BenchConflictText(int lines, int blocks)
{
  std::string text;
  int per_block = lines / blocks;
  for (int b = 0; b < blocks; b++) {
    for (int i = 0; i < per_block - 8; i++) {
      text += "int value_" + std::to_string(b) + "_" + std::to_string(i) + " = compute(" + std::to_string(i) + ");\n";
    }
    text += "<<<<<<< HEAD\nint ours = 1;\nint ours_two = 2;\n=======\nint theirs = 1;\nint theirs_two = 2;\n>>>>>>> branch\nint after = 0;\n";
  }
  return text;
}

static std::string _BenchPlainText(int lines)
{
  std::string text;
  for (int i = 0; i < lines; i++) {
    text += "int value_" + std::to_string(i) + " = compute(" + std::to_string(i) + ");\n";
  }
  return text;
}

// A conflict scan over the whole buffer: what a marker edit pays.
BENCHMARK(Conflict_Detect_20k_Lines)
{
  Buffer buf;
  buf.Insert(buf.GetEndCursor(), _BenchConflictText(20000, 200));
  size_t found = 0;

  while (state.KeepRunning()) {
    found = DetectConflictBlocks(buf).size();
  }
  assert(found == 200);

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)buf.lines.size() * state.Iterations() / total_sec, "lines/s");
  }
}

// A newline typed at the top of a 20k-line file, 100 times per iteration.
// With conflicts in the file every newline moves them, and the editor
// re-detects them (#440); without, it doesn't. The gap between the two is
// that rescan's cost per keystroke.
static void _BenchNewlines(BenchmarkState &state, const std::string &text, size_t expected_conflicts)
{
  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.rect = {0, 0, 800, 600};
  ed.ReplaceLines(0, 0, text);
  assert(ed.conflict_blocks.size() == expected_conflicts);

  const int edits = 100;
  while (state.KeepRunning()) {
    for (int i = 0; i < edits; i++) {
      ed.cursor_a = ed.cursor_b = {0, 0};
      ed.Insert("\n");
    }
  }
  assert(ed.conflict_blocks.size() == expected_conflicts);

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)edits * state.Iterations() / total_sec, "edits/s");
  }
}

BENCHMARK_WITH_CONFIG(Editor_Newline_Top_20k_With_Conflicts, 10, 1)
{
  _BenchNewlines(state, _BenchConflictText(20000, 200), 200);
}

BENCHMARK_WITH_CONFIG(Editor_Newline_Top_20k_No_Conflicts, 10, 1)
{
  _BenchNewlines(state, _BenchPlainText(20000), 0);
}

// A character typed mid-line in the middle of a 20k-line file.
BENCHMARK_WITH_CONFIG(Editor_Type_Char_20k, 10, 1)
{
  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.rect = {0, 0, 800, 600};
  ed.ReplaceLines(0, 0, _BenchPlainText(20000));

  const int edits = 200;
  while (state.KeepRunning()) {
    ed.cursor_a = ed.cursor_b = {10000, 4};
    for (int i = 0; i < edits; i++) ed.Insert("a");
  }

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)edits * state.Iterations() / total_sec, "edits/s");
  }
}

// The line diff and hunk layout behind a review: every 50th line changed in a
// 5k-line file.
BENCHMARK(Review_Diff_5k_Lines)
{
  std::string original = _BenchPlainText(5000);
  std::string proposed;
  int line = 0;
  size_t pos = 0;
  while (pos < original.size()) {
    size_t nl = original.find('\n', pos);
    std::string_view text = std::string_view(original).substr(pos, nl - pos + 1);
    if (line % 50 == 0) proposed += "int changed_" + std::to_string(line) + " = 0;\n";
    else proposed += text;
    pos = nl + 1;
    line++;
  }

  size_t hunks = 0;
  while (state.KeepRunning()) {
    ReviewLayout layout = BuildReviewLayout(original, proposed);
    hunks = layout.hunks.size();
  }
  assert(hunks == 100);

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput(5000.0 * state.Iterations() / total_sec, "lines/s");
  }
}

// The find bar's search over a whole 20k-line buffer, as it runs per
// keystroke: plain text, then a regex (which std::regex runs far slower).
static void _BenchSearch(BenchmarkState &state, std::string_view query, const SearchOptions &options, size_t expected)
{
  std::string text = _BenchPlainText(20000);
  size_t found = 0;
  while (state.KeepRunning()) {
    SearchMatcher matcher(query, options);
    found = matcher.FindAll(text).size();
  }
  assert(found == expected);

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput(20000.0 * state.Iterations() / total_sec, "lines/s");
  }
}

BENCHMARK_WITH_CONFIG(Search_Plain_20k_Lines, 10, 1)
{
  _BenchSearch(state, "compute(1", SearchOptions{}, 11111);
}

#if REDACTOR_QUICKJS
BENCHMARK_WITH_CONFIG(Search_Regex_20k_Lines, 5, 1)
{
  SearchOptions opts;
  opts.regex = true;
  _BenchSearch(state, "compute\\(1\\d*\\)", opts, 11111);
}

BENCHMARK_WITH_CONFIG(Search_Regex_NoMatch_20k_Lines, 5, 1)
{
  SearchOptions opts;
  opts.regex = true;
  _BenchSearch(state, "value_\\d+ = missing", opts, 0);
}
#endif
