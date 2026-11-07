#include "ReplaceInFiles.hpp"
#include "SearchView.hpp"
#include "Basics/FS.hpp"
#include "Basics/StringSearch.hpp"
#include "LSP/LspClient.hpp"
#include "TextEngine/Editor.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>

// A regular text file within the size limit: not a FIFO, not binary (a NUL
// in the first 8 KB, as `grep -I` and git decide it).
static bool _RfReadTextFile(const std::string &path, size_t max_bytes, std::string &out)
{
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec)) return false;
  auto size = std::filesystem::file_size(path, ec);
  if (ec || size > max_bytes) return false;
  std::optional<std::string> bytes = FS::ReadRawFileString(path);
  if (!bytes || memchr(bytes->data(), 0, std::min<size_t>(bytes->size(), 8192))) return false;
  out = std::move(*bytes);
  return true;
}

// Where each line of `text` starts.
static std::vector<size_t> _RfLineStarts(const std::string &text)
{
  std::vector<size_t> starts = {0};
  for (size_t at = 0; (at = text.find('\n', at)) != std::string::npos; ) starts.push_back(++at);
  return starts;
}

// The matches of `matcher` in `text`, as edits and preview lines; false if none.
static bool _RfPlanText(const SearchMatcher &matcher, const std::string &text, std::string_view replacement, FileReplace &file)
{
  std::vector<std::pair<size_t, size_t>> matches = matcher.FindAll(text);
  if (matches.empty()) return false;
  std::vector<size_t> starts = _RfLineStarts(text);

  size_t line = 0;
  size_t i = 0;
  while (i < matches.size()) {
    while (line + 1 < starts.size() && starts[line + 1] <= matches[i].first) line++;
    size_t begin = starts[line];
    size_t line_end = line + 1 < starts.size() ? starts[line + 1] - 1 : text.size();  // the '\n', or the end
    size_t shown_end = line_end > begin && text[line_end - 1] == '\r' ? line_end - 1 : line_end;

    ReplacePreviewLine preview;
    preview.line = (int)line + 1;
    preview.before = text.substr(begin, shown_end - begin);
    size_t copied = begin;
    for (; i < matches.size() && matches[i].first < line_end + 1; i++) {
      auto [pos, len] = matches[i];
      file.edits.push_back({(int)line, (int)(pos - begin), (int)len});
      preview.after += text.substr(copied, pos - copied);
      preview.after += replacement;
      copied = pos + len;
    }
    preview.after += text.substr(copied, shown_end - copied);
    file.preview.push_back(std::move(preview));
  }
  return true;
}

auto BuildReplacePlan(std::string_view root, std::string_view query, std::string_view replacement,
                      const OpenTextFn &open_text, const ReplaceLimits &limits) -> ReplacePlan
{
  ReplacePlan plan;
  plan.replacement = std::string(replacement);
  // Matches are within a line: a query with a line break in it matches nothing.
  if (query.empty() || root.empty() || query.find_first_of("\r\n") != std::string_view::npos) return plan;

  SearchMatcher matcher(query, SearchOptions{});
  auto visit = [&](const std::string &path) {
    FileReplace file;
    file.path = path;
    if (open_text && open_text(path, file.original, file.revision)) {
      file.from_editor = true;
    } else if (!_RfReadTextFile(path, limits.max_file_bytes, file.original)) {
      return true;
    }
    if (!_RfPlanText(matcher, file.original, replacement, file)) return true;
    if (plan.files.size() >= limits.max_files || plan.matches + file.edits.size() > limits.max_matches) {
      plan.truncated = true;
      return false;
    }
    plan.matches += file.edits.size();
    plan.files.push_back(std::move(file));
    return true;
  };

  std::string root_path(root);
  if (FS::IsDir(root_path)) WalkSearchableFiles(root_path, visit);
  else visit(root_path);
  return plan;
}

// `original` with each edit's text replaced by `replacement`.
static std::string _RfApply(const FileReplace &file, const std::string &replacement)
{
  std::vector<size_t> starts = _RfLineStarts(file.original);
  std::string out;
  size_t copied = 0;
  for (const ReplaceEdit &edit : file.edits) {
    size_t at = starts[edit.line] + edit.column;
    out.append(file.original, copied, at - copied);
    out += replacement;
    copied = at + edit.length;
  }
  out.append(file.original, copied, std::string::npos);
  return out;
}

auto ApplyReplacePlan(const ReplacePlan &plan, const std::function<Editor *(const std::string &path)> &editor_for)
  -> ReplaceOutcome
{
  ReplaceOutcome outcome;
  for (const FileReplace &file : plan.files) {
    Editor *editor = editor_for ? editor_for(file.path) : nullptr;
    if (file.from_editor) {
      // As planned only if nobody has edited the buffer since.
      if (!editor || editor->read_only || editor->buffer.revision != file.revision) {
        outcome.skipped.push_back(file.path);
        continue;
      }
      std::vector<LspTextEdit> edits;
      for (const ReplaceEdit &edit : file.edits) {
        edits.push_back({edit.line, edit.column, edit.line, edit.column + edit.length, plan.replacement});
      }
      editor->ApplyEditsAsOneStep(std::move(edits));
    } else {
      // Opened since the preview: its text is not what was planned from.
      std::optional<std::string> now = editor ? std::nullopt : FS::ReadRawFileString(file.path);
      if (!now || *now != file.original) {
        outcome.skipped.push_back(file.path);
        continue;
      }
      std::string replaced = _RfApply(file, plan.replacement);
      if (!FS::WriteRawFile(file.path, {(const U8 *)replaced.data(), replaced.size()})) {
        outcome.skipped.push_back(file.path);
        outcome.failed.push_back(file.path);
        continue;
      }
    }
    outcome.files++;
    outcome.matches += file.edits.size();
  }
  return outcome;
}
