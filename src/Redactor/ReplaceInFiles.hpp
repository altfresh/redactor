#pragma once

#include "Basics/Types.hpp"
#include <functional>
#include <string>
#include <string_view>
#include <vector>

struct Editor;

// Replace in Files: a plan, which the user previews, then applied. The plan
// is worked out from the text each file has now (an open editor's buffer, or
// the file on disk) and remembers what that was, so applying it never
// replaces something that changed since the preview.
//
// Matching is the Search panel's: plain text, ASCII case-insensitive, within
// a line. The files are the ones it searches too (no symlinks, no `.git` or
// `build*` directories, no binary files).

// One match in the text it was planned from; 0-based, in bytes.
struct ReplaceEdit
{
  int line = 0;
  int column = 0;
  int length = 0;
};

// A line the replacement changes, for the preview; line is 1-based.
struct ReplacePreviewLine
{
  int line = 0;
  std::string before;
  std::string after;
};

struct FileReplace
{
  std::string path;
  std::string original;                     // the text it was planned from
  std::vector<ReplaceEdit> edits;           // in text order
  std::vector<ReplacePreviewLine> preview;  // one per line with a match
  bool from_editor = false;                 // planned from an open editor's buffer
  U64 revision = 0;                         // that buffer's revision
};

struct ReplacePlan
{
  std::string replacement;
  std::vector<FileReplace> files;           // sorted by path; only files with matches
  size_t matches = 0;
  bool truncated = false;                   // a limit was hit: not every match is here
};

struct ReplaceLimits
{
  size_t max_matches = 20000;
  size_t max_files = 2000;
  size_t max_file_bytes = 8u * 1024 * 1024;  // bigger files are left out
};

// The text and revision of `path` if an editor has it open.
using OpenTextFn = std::function<bool(const std::string &path, std::string &text, U64 &revision)>;

// Every match of `query` under `root` (a folder, or one file), to be replaced
// by `replacement`. An empty query plans nothing.
auto BuildReplacePlan(std::string_view root, std::string_view query, std::string_view replacement,
                      const OpenTextFn &open_text, const ReplaceLimits &limits = {}) -> ReplacePlan;

struct ReplaceOutcome
{
  size_t files = 0;                    // changed
  size_t matches = 0;
  std::vector<std::string> skipped;    // changed since the preview, or not writable
  std::vector<std::string> failed;     // the subset of skipped whose write failed; left as they were
};

// Applies the plan. A file open in an editor is changed in the editor, as one
// undo step, and left unsaved; any other is written, but only if it is still
// as it was planned. `editor_for` finds the editor of a path.
auto ApplyReplacePlan(const ReplacePlan &plan, const std::function<Editor *(const std::string &path)> &editor_for)
  -> ReplaceOutcome;
