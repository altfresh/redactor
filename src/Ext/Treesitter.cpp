#include "Treesitter.hpp"
#include "Basics/Paths.hpp"
#include "Basics/Defer.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/FS.hpp"
#include "TextEngine/BufferRangeIter.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/Segmenter.hpp"
#include "TextEngine/TextEngine.hpp"
#include "tree_sitter/api.h"
#include <cctype>
#include <algorithm>
#include <cstdint>
#include <optional>
#include <regex>
#include <tuple>
#include <unordered_map>

// RAII wrapper for TSQueryCursor
struct TsQueryCursor
{
  TSQueryCursor *ptr = nullptr;

  TsQueryCursor() : ptr(ts_query_cursor_new()) {}
  ~TsQueryCursor() { if (ptr) ts_query_cursor_delete(ptr); }

  TsQueryCursor(const TsQueryCursor &) = delete;
  TsQueryCursor &operator=(const TsQueryCursor &) = delete;

  TsQueryCursor(TsQueryCursor &&other) noexcept : ptr(other.ptr) {
    other.ptr = nullptr;
  }
  TsQueryCursor &operator=(TsQueryCursor &&other) noexcept {
    if (this != &other) {
      if (ptr) ts_query_cursor_delete(ptr);
      ptr = other.ptr;
      other.ptr = nullptr;
    }
    return *this;
  }

  TSQueryCursor *get() const { return ptr; }
  operator TSQueryCursor *() const { return ptr; }
  explicit operator bool() const { return ptr != nullptr; }
};

// RAII wrapper for TSRange buffer returned by ts_tree_get_changed_ranges
struct TsChangedRanges
{
  TSRange *ranges = nullptr;
  uint32_t count = 0;

  TsChangedRanges(const TSTree *old_tree, const TSTree *new_tree) {
    ranges = ts_tree_get_changed_ranges(old_tree, new_tree, &count);
  }
  ~TsChangedRanges() {
    if (ranges) free(ranges);
  }

  TsChangedRanges(const TsChangedRanges &) = delete;
  TsChangedRanges &operator=(const TsChangedRanges &) = delete;

  TsChangedRanges(TsChangedRanges &&other) noexcept : ranges(other.ranges), count(other.count) {
    other.ranges = nullptr;
    other.count = 0;
  }
  TsChangedRanges &operator=(TsChangedRanges &&other) noexcept {
    if (this != &other) {
      if (ranges) free(ranges);
      ranges = other.ranges;
      count = other.count;
      other.ranges = nullptr;
      other.count = 0;
    }
    return *this;
  }

  const TSRange *get() const { return ranges; }
  const TSRange &operator[](size_t i) const { return ranges[i]; }
  uint32_t size() const { return count; }
  explicit operator bool() const { return ranges != nullptr; }
};
#include <regex>
#include <tuple>
#include <unordered_map>

extern "C" 
const TSLanguage *tree_sitter_cpp(void);
extern "C" 
const TSLanguage *tree_sitter_markdown(void);
extern "C"
const TSLanguage *tree_sitter_markdown_inline(void);
extern "C"
const TSLanguage *tree_sitter_html(void);
extern "C"
const TSLanguage *tree_sitter_typescript(void);
extern "C"
const TSLanguage *tree_sitter_python(void);
extern "C"
const TSLanguage *tree_sitter_php(void);
extern "C"
const TSLanguage *tree_sitter_sql(void);
extern "C"
const TSLanguage *tree_sitter_json(void);
extern "C"
const TSLanguage *tree_sitter_toml(void);
extern "C"
const TSLanguage *tree_sitter_astro(void);
extern "C"
const TSLanguage *tree_sitter_css(void);
extern "C"
const TSLanguage *tree_sitter_scss(void);
extern "C"
const TSLanguage *tree_sitter_bash(void);
extern "C"
const TSLanguage *tree_sitter_rust(void);
extern "C"
const TSLanguage *tree_sitter_go(void);
extern "C"
const TSLanguage *tree_sitter_diff(void);


// The document's text as tree-sitter sees it: the buffer's lines joined with '\n', and no
// newline after the last one. Nothing is copied up front. A read hands out a pointer into
// the buffer's own line, so a keystroke no longer rebuilds the whole file. Reads come in
// document order, so the line the last read was in is remembered and usually still the one.
class _TS_Doc
{
public:
  explicit _TS_Doc(const Buffer &buffer) : source(buffer) {
    for (const BufferLine &bl : source.lines) size += (U32)bl.data.size() + 1;
    if (size > 0) size--;
  }

  U32 Size() const { return size; }

  // The bytes from pos to the end of its line; just the newline when pos is on it.
  // Valid until the buffer changes. pos must be below Size().
  std::string_view Chunk(U32 pos) const {
    static constexpr char newline[] = "\n";
    if (pos >= size) return {};

    while (cur_line > 0 && pos < line_start) {
      cur_line--;
      line_start -= (U32)source.lines[cur_line].data.size() + 1;
    }
    while (cur_line + 1 < (int)source.lines.size() && pos >= line_start + (U32)source.lines[cur_line].data.size() + 1) {
      line_start += (U32)source.lines[cur_line].data.size() + 1;
      cur_line++;
    }

    const std::string &text = source.lines[cur_line].data;
    U32 offset = pos - line_start;
    if (offset < text.size()) return { text.data() + offset, text.size() - offset };
    return { newline, 1 };
  }

private:
  const Buffer &source;
  U32 size = 0;
  // The line the last Chunk came from, and the document offset of its first byte.
  mutable int cur_line = 0;
  mutable U32 line_start = 0;
};

// A window [base, base + size) of a _TS_Doc: the whole document, or a part of it that an
// injection covers. Offsets given to its methods are relative to the window.
struct _TS_Text
{
  const _TS_Doc *doc;
  U32 base;
  U32 size;

  static auto Whole(const _TS_Doc &doc) -> _TS_Text { return { &doc, 0, doc.Size() }; }

  auto Sub(U32 start, U32 end) const -> _TS_Text { return { doc, base + start, end - start }; }

  // Bytes [start, end) of the window. A view into the buffer when they lie in one line,
  // otherwise they are copied into scratch, which must outlive the view.
  auto Slice(U32 start, U32 end, std::string &scratch) const -> std::string_view {
    if (start >= end || end > size) return {};
    U32 pos = base + start;
    U32 stop = base + end;
    std::string_view first = doc->Chunk(pos);
    if (first.size() >= stop - pos) return first.substr(0, stop - pos);

    scratch.clear();
    while (pos < stop) {
      std::string_view chunk = doc->Chunk(pos).substr(0, stop - pos);
      scratch.append(chunk);
      pos += (U32)chunk.size();
    }
    return scratch;
  }
};

// Hands tree-sitter the window's text a chunk at a time.
static const char *_TS_ReadText(void *payload, uint32_t byte_index, TSPoint, uint32_t *bytes_read)
{
  const _TS_Text &text = *static_cast<const _TS_Text *>(payload);
  if (byte_index >= text.size) {
    *bytes_read = 0;
    return "";
  }
  std::string_view chunk = text.doc->Chunk(text.base + byte_index).substr(0, text.size - byte_index);
  *bytes_read = (uint32_t)chunk.size();
  return chunk.data();
}

// Parses the window, reusing old_tree's nodes where they still fit. The window must
// outlive the call; tree-sitter reads it only while the call runs.
static TSTree *_TS_Parse(TSParser *parser, const TSTree *old_tree, _TS_Text text)
{
  TSInput input = { &text, _TS_ReadText, TSInputEncodingUTF8, nullptr };
  return ts_parser_parse(parser, old_tree, input);
}

static bool _TS_EvalPredicates(const TSQuery *query, const TSQueryMatch &match, const _TS_Text &data, std::string_view *fixed_language);

// Paints every capture of `query` over `root` into `seg`, shifted by `offset` bytes
// (non-zero when `root` is a slice of the document). `data` is the text `root` was
// parsed from, for predicates like (#match? @type "^[A-Z]") that look at it.
//
// Where captures overlap, the later pattern in the query wins: highlights.scm files
// Paints every capture of `query` over `root` into `seg`, shifted by `offset` bytes
// (non-zero when `root` is a slice of the document). `data` is the text `root` was
// parsed from, for predicates like (#match? @type "^[A-Z]") that look at it.
// When range_start / range_end are specified, only captures intersecting that range
// are queried and painted, and seg is indexed relative to range_start.
//
// Where captures overlap, the later pattern in the query wins: highlights.scm files
// put a general pattern like (identifier) @variable first and more specific ones
// (function names, calls) after it. Matches come back ordered by where they start,
// so painting them as they come let the general match, starting at the name,
// override a specific one starting earlier (at `def`/`function`).
static void _TS_PaintCaptures(TSQuery *query, const HighlightScopes &hl, Rgba default_color, Segmenter &seg,
                              TSNode root, U32 offset, const _TS_Text &data,
                              uint32_t range_start = 0, uint32_t range_end = UINT32_MAX)
{
  struct CapturePaint
  {
    U32 start, end;
    Rgba color;
    U32 pattern;
  };
  std::vector<CapturePaint> paints;

  // The color of each capture name, looked up once per name rather than once per
  // capture, which built and hashed a scope string for every token in the document.
  std::vector<std::optional<Rgba>> capture_colors(ts_query_capture_count(query));
  for (U32 i = 0; i < capture_colors.size(); i++) {
    U32 length;
    auto name = ts_query_capture_name_for_id(query, i, &length);
    auto map_id = hl.Map("editor.scope." + std::string(name, length));
    if (map_id != 0) capture_colors[i] = hl.GetOr(map_id, { default_color }).color;
  }

  TsQueryCursor query_cursor;
  if (range_start > 0 || range_end < UINT32_MAX) {
    uint32_t q_start = (range_start > offset) ? range_start - offset : 0;
    uint32_t q_end = (range_end > offset) ? std::min((uint32_t)(range_end - offset), data.size) : 0;
    if (q_start < q_end) {
      ts_query_cursor_set_byte_range(query_cursor, q_start, q_end);
    }
  }
  ts_query_cursor_exec(query_cursor, query, root);
  TSQueryMatch match;
  while (ts_query_cursor_next_match(query_cursor, &match)) {
    // Without this, a pattern like ((identifier) @constant (#match? ...)) would
    // paint every identifier.
    std::string_view unused_language;
    if (!_TS_EvalPredicates(query, match, data, &unused_language)) continue;
    for (uint32_t i=0; i<match.capture_count; i++) {
      const std::optional<Rgba> &color = capture_colors[match.captures[i].index];
      if (!color) continue;

      uint32_t start = offset + ts_node_start_byte(match.captures[i].node);
      uint32_t end   = offset + ts_node_end_byte(match.captures[i].node);
      if (range_start > 0 || range_end < UINT32_MAX) {
        if (end <= range_start || start >= range_end) continue;
      }

      paints.push_back({
        start,
        end,
        *color,
        match.pattern_index
      });
    }
  }

  // Stable: within one pattern, matches keep their document order.
  std::stable_sort(paints.begin(), paints.end(),
                   [](const CapturePaint &a, const CapturePaint &b) { return a.pattern < b.pattern; });
  for (const CapturePaint &p : paints) {
    int64_t s = std::max((int64_t)p.start, (int64_t)range_start) - (int64_t)range_start;
    int64_t e = std::min((int64_t)p.end, (int64_t)range_end) - (int64_t)range_start;
    if (e > s) {
      seg.Paint(s, e, p.color);
    }
  }
}

// A range of the document that another language highlights.
struct _TS_Injection
{
  U32 start;
  U32 end;
  const TreeSitter::LanguageInfo *language;
  bool from_capture;  // the language came from an @injection.language capture, not a #set!
  U32 pattern;
};

// The text a node covers; see _TS_Text::Slice for scratch.
static std::string_view _TS_NodeText(TSNode node, const _TS_Text &data, std::string &scratch)
{
  return data.Slice(ts_node_start_byte(node), ts_node_end_byte(node), scratch);
}

static std::string_view _TS_StringValue(const TSQuery *query, U32 id)
{
  U32 length;
  const char *str = ts_query_string_value_for_id(query, id, &length);
  return std::string_view(str, length);
}

// A #match? pattern, compiled once per distinct pattern (per thread, as highlighting
// can run off the main thread). nullptr if it isn't a regex std::regex accepts.
static const std::regex *_TS_Regex(std::string_view pattern)
{
  thread_local std::unordered_map<std::string, std::optional<std::regex>> cache;
  auto [it, inserted] = cache.try_emplace(std::string(pattern));
  if (inserted) {
    try {
      it->second.emplace(it->first, std::regex::ECMAScript | std::regex::optimize);
    } catch (const std::regex_error &) {
      Doctor::LogWarning("tree-sitter query: can't compile #match? pattern \"%s\"", it->first.c_str());
    }
  }
  return it->second ? &*it->second : nullptr;
}

// Evaluates the predicates of the pattern behind `match`:
//   (#eq? @capture "text") and (#not-eq? ...)          a capture against a string or another capture
//   (#match? @capture "regex") and (#not-match? ...)   a regex found anywhere in the capture's text
//   (#any-of? @capture "a" "b" ...) and (#not-any-of? ...)
//   (#set! injection.language "name")                  the language, when it is fixed
// Anything else is ignored, as tree-sitter itself does. Returns false if the match
// has to be dropped.
static bool _TS_EvalPredicates(const TSQuery *query, const TSQueryMatch &match, const _TS_Text &data, std::string_view *fixed_language)
{
  U32 step_count;
  const TSQueryPredicateStep *steps = ts_query_predicates_for_pattern(query, match.pattern_index, &step_count);

  // The text an argument stands for; false if it names a capture this match doesn't have.
  auto arg_text = [&](const TSQueryPredicateStep &step, std::string_view &out, std::string &scratch) {
    if (step.type == TSQueryPredicateStepTypeString) {
      out = _TS_StringValue(query, step.value_id);
      return true;
    }
    for (U32 i = 0; i < match.capture_count; i++) {
      if (match.captures[i].index == step.value_id) {
        out = _TS_NodeText(match.captures[i].node, data, scratch);
        return true;
      }
    }
    return false;
  };

  for (U32 i = 0; i < step_count;) {
    U32 end = i;
    while (end < step_count && steps[end].type != TSQueryPredicateStepTypeDone) end++;

    // steps[i] is the predicate's name, steps[i+1 .. end) its arguments
    std::string_view name = _TS_StringValue(query, steps[i].value_id);
    U32 argc = end - i - 1;

    if ((name == "eq?" || name == "not-eq?") && argc == 2) {
      std::string_view a, b;
      std::string scratch_a, scratch_b;
      bool equal = arg_text(steps[i + 1], a, scratch_a) && arg_text(steps[i + 2], b, scratch_b) && a == b;
      if ((name == "eq?") != equal) return false;
    } else if ((name == "match?" || name == "not-match?") && argc == 2 &&
               steps[i + 2].type == TSQueryPredicateStepTypeString) {
      std::string_view text;
      std::string scratch;
      const std::regex *regex = _TS_Regex(_TS_StringValue(query, steps[i + 2].value_id));
      bool found = arg_text(steps[i + 1], text, scratch) && regex && std::regex_search(text.begin(), text.end(), *regex);
      if ((name == "match?") != found) return false;
    } else if ((name == "any-of?" || name == "not-any-of?") && argc >= 2) {
      std::string_view text;
      std::string scratch;
      bool any = false;
      if (arg_text(steps[i + 1], text, scratch)) {
        for (U32 j = i + 2; j < end && !any; j++) {
          any = steps[j].type == TSQueryPredicateStepTypeString && _TS_StringValue(query, steps[j].value_id) == text;
        }
      }
      if ((name == "any-of?") != any) return false;
    } else if (name == "set!" && argc == 2 && steps[i + 1].type == TSQueryPredicateStepTypeString &&
               steps[i + 2].type == TSQueryPredicateStepTypeString &&
               _TS_StringValue(query, steps[i + 1].value_id) == "injection.language") {
      *fixed_language = _TS_StringValue(query, steps[i + 2].value_id);
    }
    i = end + 1;
  }
  return true;
}

// Logs the predicates in an injections.scm that _TS_EvalPredicates doesn't know, so a
// query written against another editor's conventions doesn't fail silently.
static void _TS_WarnAboutPredicates(const TSQuery *query, std::string_view where)
{
  for (U32 pattern = 0; pattern < ts_query_pattern_count(query); pattern++) {
    U32 step_count;
    const TSQueryPredicateStep *steps = ts_query_predicates_for_pattern(query, pattern, &step_count);
    for (U32 i = 0; i < step_count;) {
      U32 end = i;
      while (end < step_count && steps[end].type != TSQueryPredicateStepTypeDone) end++;
      std::string_view name = _TS_StringValue(query, steps[i].value_id);
      if (name != "eq?" && name != "not-eq?" && name != "match?" && name != "not-match?" &&
          name != "any-of?" && name != "not-any-of?" && name != "set!") {
        Doctor::LogWarning("%.*s: predicate #%.*s isn't supported and is ignored", (int)where.size(), where.data(), (int)name.size(), name.data());
      }
      i = end + 1;
    }
  }
}

// Finds what the injection query says another language highlights: every match with an
// @injection.content capture, in the language named by an @injection.language capture
// or by (#set! injection.language "..."). Two patterns can claim the same range (a plain
// <style> and one with lang="scss"): a language named by a capture wins over a fixed one,
// and between equals the later pattern wins. A name that isn't in the language table
// drops that match.
static void _TS_CollectInjections(const TreeSitter &ts, const _TS_Text &data, TSNode root,
                                  std::vector<_TS_Injection> &out,
                                  uint32_t range_start = 0, uint32_t range_end = UINT32_MAX)
{
  const TSQuery *query = ts.injection_query;

  U32 content_id = UINT32_MAX;
  U32 language_id = UINT32_MAX;
  for (U32 i = 0; i < ts_query_capture_count(query); i++) {
    // Two statements: function arguments are unsequenced, so reading `length`
    // in the same call that fills it in may read it uninitialized.
    U32 length;
    const char *chars = ts_query_capture_name_for_id(query, i, &length);
    std::string_view name(chars, length);
    if (name == "injection.content") content_id = i;
    else if (name == "injection.language") language_id = i;
  }
  if (content_id == UINT32_MAX) return;

  TsQueryCursor cursor;
  if (range_start > 0 || range_end < UINT32_MAX) {
    ts_query_cursor_set_byte_range(cursor, range_start, range_end);
  }
  ts_query_cursor_exec(cursor, query, root);
  TSQueryMatch match;
  while (ts_query_cursor_next_match(cursor, &match)) {
    std::string_view language_name;
    if (!_TS_EvalPredicates(query, match, data, &language_name)) continue;

    TSNode content = {};
    bool has_content = false;
    bool from_capture = false;
    std::string language_scratch;
    for (U32 i = 0; i < match.capture_count; i++) {
      if (match.captures[i].index == content_id) {
        content = match.captures[i].node;
        has_content = true;
      } else if (match.captures[i].index == language_id) {
        language_name = _TS_NodeText(match.captures[i].node, data, language_scratch);
        from_capture = true;
      }
    }
    if (!has_content) continue;

    const TreeSitter::LanguageInfo *language = TreeSitter::FindLanguageByName(language_name);
    if (!language) continue;

    U32 start = ts_node_start_byte(content);
    U32 end   = ts_node_end_byte(content);
    if (start >= end || end > data.size) continue;
    if (range_start > 0 || range_end < UINT32_MAX) {
      if (end <= range_start || start >= range_end) continue;
    }

    _TS_Injection candidate = {start, end, language, from_capture, match.pattern_index};
    bool claimed = false;
    for (_TS_Injection &existing : out) {
      if (existing.start != start || existing.end != end) continue;
      if (std::tie(candidate.from_capture, candidate.pattern) > std::tie(existing.from_capture, existing.pattern)) {
        existing = candidate;
      }
      claimed = true;
      break;
    }
    if (!claimed) out.push_back(candidate);
  }
}

// Parses each injected range with its own language and paints the captures over the
// outer ones, so the two share one Segmenter and no line has to be split. `data` is the
// text `tree` was parsed from, which starts `offset` bytes into the document.
static void _TS_PaintInjections(const TreeSitter &ts, const HighlightScopes &hl, Rgba default_color,
                                const _TS_Text &data, Segmenter &seg, TSTree *tree, U32 offset,
                                uint32_t range_start = 0, uint32_t range_end = UINT32_MAX)
{
  if (!ts.injection_query) return;

  std::vector<_TS_Injection> injections;
  _TS_CollectInjections(ts, data, ts_tree_root_node(tree), injections, range_start, range_end);

  for (const _TS_Injection &injection : injections) {
    if (range_start > 0 || range_end < UINT32_MAX) {
      if (offset + injection.end <= range_start || offset + injection.start >= range_end) continue;
    }
    TreeSitter *inner = ts.GetInjected(injection.language->language);
    _TS_Text text = data.Sub(injection.start, injection.end);

    TsTree inner_tree(_TS_Parse(inner->parser, nullptr, text));
    if (!inner_tree) continue;
    _TS_PaintCaptures(inner->query, hl, default_color, seg, ts_tree_root_node(inner_tree),
                      offset + injection.start, text, range_start, range_end);
    _TS_PaintInjections(*inner, hl, default_color, text, seg, inner_tree,
                        offset + injection.start, range_start, range_end);
  }
}

// Adds to `out` the byte ranges (in the document) of the captures of `ts`'s query
// named one of `names` over `root`, then those of the languages injected into
// it, within [range_start, range_end). `root` was parsed from `data`, which
// starts `offset` bytes into the document.
static void _TS_CollectCaptures(const TreeSitter &ts, const std::vector<std::string_view> &names,
                                TSNode root, U32 offset, const _TS_Text &data,
                                U32 range_start, U32 range_end, std::vector<std::pair<U32, U32>> &out)
{
  const TSQuery *query = ts.query;
  std::vector<bool> wanted(ts_query_capture_count(query));
  for (U32 i = 0; i < wanted.size(); i++) {
    U32 length;
    const char *chars = ts_query_capture_name_for_id(query, i, &length);
    std::string_view name(chars, length);
    for (std::string_view w : names) {
      if (name == w || (name.size() > w.size() && name.starts_with(w) && name[w.size()] == '.')) wanted[i] = true;
    }
  }

  uint32_t q_start = range_start > offset ? range_start - offset : 0;
  uint32_t q_end = range_end > offset ? std::min(range_end - offset, data.size) : 0;
  if (q_start >= q_end) return;
  TsQueryCursor cursor;
  ts_query_cursor_set_byte_range(cursor, q_start, q_end);
  ts_query_cursor_exec(cursor, query, root);
  TSQueryMatch match;
  while (ts_query_cursor_next_match(cursor, &match)) {
    std::string_view unused_language;
    if (!_TS_EvalPredicates(query, match, data, &unused_language)) continue;
    for (U32 i = 0; i < match.capture_count; i++) {
      if (!wanted[match.captures[i].index]) continue;
      U32 start = std::max(offset + ts_node_start_byte(match.captures[i].node), range_start);
      U32 end = std::min(offset + ts_node_end_byte(match.captures[i].node), range_end);
      if (start < end) out.push_back({start, end});
    }
  }

  if (!ts.injection_query) return;
  std::vector<_TS_Injection> injections;
  _TS_CollectInjections(ts, data, root, injections, q_start, q_end);
  for (const _TS_Injection &injection : injections) {
    TreeSitter *inner = ts.GetInjected(injection.language->language);
    _TS_Text text = data.Sub(injection.start, injection.end);
    TsTree inner_tree(_TS_Parse(inner->parser, nullptr, text));
    if (!inner_tree) continue;
    _TS_CollectCaptures(*inner, names, ts_tree_root_node(inner_tree), offset + injection.start, text,
                        range_start, range_end, out);
  }
}

// Highlights a range of whole lines [start_line, end_line] within buf.
static bool _TS_TokenizeRange(const TreeSitter &ts, const HighlightScopes &hl, const Buffer &buf,
                              const _TS_Text &data, int start_line, int end_line,
                              std::vector<TextLine> &out_lines, TSTree *tree)
{
  if (start_line < 0 || end_line >= (int)buf.lines.size() || start_line > end_line) {
    return false;
  }

  uint32_t range_start = (uint32_t)buf.CursorToByteOffset({start_line, 0});
  uint32_t range_end = (end_line + 1 < (int)buf.lines.size())
    ? (uint32_t)buf.CursorToByteOffset({end_line + 1, 0})
    : data.size;

  if (range_end <= range_start) {
    out_lines.assign(end_line - start_line + 1, {});
    return true;
  }

  uint32_t range_size = range_end - range_start;
  Segmenter seg(range_size);
  Rgba default_color = hl.GetOr(hl.Map("ui.text"), { 0xCCCCCCFF }).color;

  _TS_PaintCaptures(ts.query, hl, default_color, seg, ts_tree_root_node(tree), 0, data, range_start, range_end);
  _TS_PaintInjections(ts, hl, default_color, data, seg, tree, 0, range_start, range_end);

  out_lines.clear();
  out_lines.push_back({});

  std::vector<Segmenter::Segment> segmenter_segments = seg.GetSegments();

  BufferByteIter bit{};
  bit.cursor = { start_line, 0 };
  bit.started = false;
  bit.index_for_line = 0;
  bit.remaining_for_column = 0;

  for (auto &segment : segmenter_segments) {
    if (segment.id == 0) {
      segment.id = default_color;
    }

    BufferCurs from = bit.cursor;
    for (UZ i = 0; i < segment.size; i++) {
      buf.NextByteIter(bit);
    }
    BufferCurs to = bit.cursor;

    BufferRangeIter bri({from, to}, buf);
    while (bri.Going()) {
      BufferRange r = bri.Next();
      if (out_lines.empty()) out_lines.push_back({});
      if (r.from.line >= start_line && r.from.line <= end_line) {
        if (r.from.line != r.to.line || r.from.column != r.to.column) {
          out_lines.back().segments.push_back(TextSeg{
            .range = r,
            .color = Rgba(segment.id),
          });
        }
      }
      if (bri.Going()) {
        if (out_lines.size() < (size_t)(end_line - start_line + 1)) {
          out_lines.push_back({});
        }
      }
    }
  }

  while (out_lines.size() < (size_t)(end_line - start_line + 1)) {
    out_lines.push_back({});
  }

  return true;
}

auto _TS_Tokenize(const TreeSitter &ts, const HighlightScopes &hl, const Buffer &buf, const _TS_Text &data, std::vector<TextLine> &lines, TSTree *tree) -> void
{
  if (buf.lines.empty()) {
    lines.clear();
    return;
  }
  _TS_TokenizeRange(ts, hl, buf, data, 0, (int)buf.lines.size() - 1, lines, tree);
}

// One row per language. JS/TS reuse the C++ grammar and query (there is no
// TypeScript grammar yet), and MARKDOWN_INLINE is only ever used inside a
// markdown document, so it has no file extensions.
auto TreeSitter::Languages() -> const std::vector<LanguageInfo> &
{
  static const std::vector<LanguageInfo> languages = {
    {Language::CPP,             "cpp",             tree_sitter_cpp,             "cpp",             {".cpp", ".c", ".h", ".hpp", ".cxx", ".cc"}},
    {Language::JSTS,            "typescript",      tree_sitter_typescript,      "typescript",      {".ts", ".js", ".tsx", ".jsx", ".mts", ".mjs"}},
    {Language::HTML,            "html",            tree_sitter_html,            "html",            {".html", ".htm"}},
    {Language::PYTHON,          "python",          tree_sitter_python,          "python",          {".py", ".pyw", ".pyi"}},
    {Language::PHP,             "php",             tree_sitter_php,             "php",             {".php", ".phtml", ".php3", ".php4", ".php5", ".php7", ".php8", ".phps"}},
    {Language::SQL,             "sql",             tree_sitter_sql,             "sql",             {".sql"}},
    {Language::JSON,            "json",            tree_sitter_json,            "json",            {".json", ".jsonc"}},
    {Language::TOML,            "toml",            tree_sitter_toml,            "toml",            {".toml"}},
    {Language::ASTRO,           "astro",           tree_sitter_astro,           "astro",           {".astro"}},
    {Language::CSS,             "css",             tree_sitter_css,             "css",             {".css"}},
    {Language::SCSS,            "scss",            tree_sitter_scss,            "scss",            {".scss"}},
    {Language::BASH,            "bash",            tree_sitter_bash,            "bash",            {".sh", ".bash"}},
    {Language::RUST,            "rust",            tree_sitter_rust,            "rust",            {".rs"}},
    {Language::GO,              "go",              tree_sitter_go,              "go",              {".go"}},
    {Language::DIFF,            "diff",            tree_sitter_diff,            "diff",            {".patch"}}, // .diff files open in the built-in diff viewer
    {Language::MARKDOWN,        "markdown",        tree_sitter_markdown,        "markdown",        {".md", ".markdown"}},
    {Language::MARKDOWN_INLINE, "markdown-inline", tree_sitter_markdown_inline, "markdown-inline", {}},
  };
  return languages;
}

auto TreeSitter::FindLanguageForFence(std::string_view tag) -> Language
{
  std::string name;
  for (char c : tag) {
    if (c == ' ' || c == '{' || c == ',') break; // "python title=x", "js{1,3}"
    name += (char)tolower((unsigned char)c);
  }
  if (name.empty()) return Language::NONE;
  static const std::pair<const char *, const char *> aliases[] = {
    {"c++", "cpp"}, {"javascript", "typescript"}, {"python3", "python"}, {"py3", "python"},
    {"shell", "bash"}, {"zsh", "bash"}, {"golang", "go"},
  };
  for (auto [alias, real] : aliases) {
    if (name == alias) name = real;
  }
  if (const auto *info = FindLanguageByName(name)) {
    return info->language == Language::MARKDOWN_INLINE ? Language::NONE : info->language;
  }
  for (const auto &info : Languages()) {
    for (std::string_view ext : info.extensions) {
      if (ext.size() == name.size() + 1 && ext.substr(1) == name) return info.language;
    }
  }
  return Language::NONE;
}

auto TreeSitter::FindLanguage(Language lang) -> const LanguageInfo *
{
  for (const LanguageInfo &info : Languages()) {
    if (info.language == lang) return &info;
  }
  return nullptr;
}

auto TreeSitter::FindLanguageByName(std::string_view name) -> const LanguageInfo *
{
  for (const LanguageInfo &info : Languages()) {
    if (info.name == name) return &info;
  }
  return nullptr;
}

// Reads a bundled file. Looks in the resource root first, like every other bundled
// file, so this works wherever the app was launched from and in the web build's
// virtual filesystem; the cwd-relative guesses stay as fallbacks.
static std::optional<std::string> _TS_ReadBundledFile(std::string_view path)
{
  auto file = FS::ReadRawFileString(Paths::Resource(path.starts_with("../") ? path.substr(3) : path));
  if (!file.has_value()) {
    file = FS::ReadRawFileString(path);
  }
  if (!file.has_value() && path.starts_with("../")) {
    file = FS::ReadRawFileString(path.substr(3));
  }
  if (!file.has_value() && !path.starts_with("../")) {
    file = FS::ReadRawFileString("../" + std::string(path));
  }
  return file;
}

// Injections can nest (an injected language with an injections.scm of its own), but
// not without limit.
static constexpr int MAX_INJECTION_DEPTH = 2;

TreeSitter::TreeSitter(Language lang, int depth)
  : injection_depth(depth)
{
  trace_log("Init treesitter");

  // Anything without a row (Language::NONE) is treated as markdown.
  const LanguageInfo *info = FindLanguage(lang);
  if (!info) info = FindLanguage(Language::MARKDOWN);

  parser.Reset(ts_parser_new());
  ts_parser_set_language(parser, info->grammar());

  std::string dir = "../extensions/treesitter/" + std::string(info->query_dir);

  auto file = _TS_ReadBundledFile(dir + "/highlights.scm");
  if (!file.has_value()) {
    Doctor::Fatal("Failed to open highlighter scheme");
  }

  U32 query_error_offset;
  TSQueryError query_error;
  this->query.Reset(ts_query_new(ts_parser_language(parser), file->c_str(), file->size(), &query_error_offset, &query_error));
  if (!this->query) {
    Doctor::Fatal("Query parsing error: %s %d:%d\n", file->c_str()+query_error_offset, query_error_offset, query_error);
  }

  // Optional: which parts of a document another language highlights. A broken one
  // is logged rather than fatal, so it can't stop a file from opening.
  if (injection_depth < MAX_INJECTION_DEPTH) {
    auto injections = _TS_ReadBundledFile(dir + "/injections.scm");
    if (injections.has_value()) {
      this->injection_query.Reset(ts_query_new(ts_parser_language(parser), injections->c_str(), injections->size(), &query_error_offset, &query_error));
      if (!this->injection_query) {
        Doctor::LogError("%.*s injections.scm: query error %d at offset %d", (int)info->name.size(), info->name.data(), (int)query_error, (int)query_error_offset);
      } else {
        _TS_WarnAboutPredicates(this->injection_query, std::string(info->name) + " injections.scm");
      }
    }
  }
}

auto TreeSitter::GetInjected(Language lang) const -> TreeSitter *
{
  auto it = injected.find(lang);
  if (it == injected.end()) {
    it = injected.emplace(lang, Box<TreeSitter>::Make(lang, injection_depth + 1)).first;
  }
  return it->second.get();
}

auto TreeSitter::Reparse(const HighlightScopes &hl, const Buffer &buf) -> void
{
  _TS_Doc doc(buf);
  _TS_Text text = _TS_Text::Whole(doc);

  tree.Reset(_TS_Parse(parser, NULL, text));
  if (tree) {
    _TS_Tokenize(*this, hl, buf, text, lines, tree);
  }
}

// TSPoint columns are bytes within the row, where BufferCurs columns are
// characters. The buffer already holds the edit: an insert's text is in it, a
// removal's text is gone and only edit.value says what it was.
auto TreeSitter::InputEdit(const Buffer &buf, const TextEdit &edit) -> TSInputEdit
{
  auto point_at = [&](BufferCurs curs, U64 byte) -> TSPoint {
    return { (uint32_t)curs.line, (uint32_t)(byte - buf.CursorToByteOffset({curs.line, 0})) };
  };

  TSInputEdit ts_edit;
  uint32_t start_byte = (uint32_t)buf.CursorToByteOffset(edit.range.from);
  ts_edit.start_byte = start_byte;
  ts_edit.start_point = point_at(edit.range.from, start_byte);

  if (edit.kind == TextEdit::Kind::INSERT) {
    uint32_t new_end_byte = (uint32_t)buf.CursorToByteOffset(edit.range.to);
    ts_edit.old_end_byte = start_byte;
    ts_edit.new_end_byte = new_end_byte;
    ts_edit.old_end_point = ts_edit.start_point;
    ts_edit.new_end_point = point_at(edit.range.to, new_end_byte);
  } else {
    // REMOVE: the old end point is where the removed text ended.
    ts_edit.old_end_byte = start_byte + (uint32_t)edit.value.size();
    ts_edit.new_end_byte = start_byte;
    ts_edit.old_end_point = ts_edit.start_point;
    for (char c : edit.value) {
      if (c == '\n') {
        ts_edit.old_end_point.row++;
        ts_edit.old_end_point.column = 0;
      } else {
        ts_edit.old_end_point.column++;
      }
    }
    ts_edit.new_end_point = ts_edit.start_point;
  }
  return ts_edit;
}

auto TreeSitter::Edit(const HighlightScopes &hl, const Buffer &buf, const TextEdit &edit) -> void
{
  if (!tree) {
    Reparse(hl, buf);
    return;
  }

  TSInputEdit ts_edit = InputEdit(buf, edit);
  ts_tree_edit(tree, &ts_edit);

  _TS_Doc doc(buf);
  _TS_Text text = _TS_Text::Whole(doc);
  TsTree new_tree(_TS_Parse(parser, tree, text));
  if (!new_tree) {
    Reparse(hl, buf);
    return;
  }

  TsChangedRanges ts_ranges(tree, new_tree);

  uint32_t min_start = ts_edit.start_byte;
  uint32_t max_end = std::max(ts_edit.start_byte, ts_edit.new_end_byte);
  for (uint32_t i = 0; i < ts_ranges.size(); i++) {
    min_start = std::min(min_start, ts_ranges[i].start_byte);
    max_end = std::max(max_end, ts_ranges[i].end_byte);
  }

  tree.Reset(new_tree.Release());

  int old_lines_count = (int)this->lines.size();
  int new_lines_count = (int)buf.lines.size();
  int line_delta = new_lines_count - old_lines_count;

  int start_line = buf.ByteOffsetToCursor(min_start).line;
  int end_line = buf.ByteOffsetToCursor(max_end).line;

  start_line = std::clamp(start_line, 0, std::max(0, new_lines_count - 1));
  end_line = std::clamp(end_line, start_line, std::max(0, new_lines_count - 1));

  int old_resume_line = (end_line + 1) - line_delta;

  // Old lines before old_resume_line that the edit reaches would be kept twice.
  if (old_resume_line < 0 || old_resume_line > old_lines_count || old_resume_line < start_line || old_lines_count == 0) {
    _TS_Tokenize(*this, hl, buf, text, this->lines, tree);
    return;
  }

  std::vector<TextLine> rehighlighted;
  if (!_TS_TokenizeRange(*this, hl, buf, text, start_line, end_line, rehighlighted, tree) ||
      rehighlighted.size() != (size_t)(end_line - start_line + 1)) {
    _TS_Tokenize(*this, hl, buf, text, this->lines, tree);
    return;
  }

  // Lines after the edit keep their place and move up or down by line_delta.
  if (line_delta != 0) {
    for (int i = old_resume_line; i < old_lines_count; i++) {
      for (auto &seg : this->lines[i].segments) {
        seg.range.from.line += line_delta;
        seg.range.to.line += line_delta;
      }
    }
  }

  // Swap the edited lines in place. This moves the lines rather than copying them into a
  // new vector, so no line vector is allocated unless the file grew past its capacity.
  this->lines.erase(this->lines.begin() + start_line, this->lines.begin() + old_resume_line);
  this->lines.insert(this->lines.begin() + start_line,
                     std::make_move_iterator(rehighlighted.begin()), std::make_move_iterator(rehighlighted.end()));
}

auto TreeSitter::GetSegments() const -> const std::vector<TextLine> &
{
  return this->lines;
}


auto TreeSitter::CaptureRanges(const Buffer &buf, const std::vector<std::string_view> &names,
                               int line_from, int line_to) const -> std::vector<BufferRange>
{
  std::vector<BufferRange> ranges;
  line_from = std::max(line_from, 0);
  line_to = std::min(line_to, (int)buf.lines.size() - 1);
  if (!tree || line_from > line_to) return ranges;

  // Where each line of the range starts in the document.
  std::vector<U32> starts;
  U32 at = 0;
  for (int l = 0; l < line_from; l++) at += (U32)buf.lines[l].data.size() + 1;
  for (int l = line_from; l <= line_to; l++) {
    starts.push_back(at);
    at += (U32)buf.lines[l].data.size() + 1;
  }
  U32 range_start = starts.front();
  U32 range_end = at - 1;  // the last line's end, not past its newline
  if (range_end <= range_start) return ranges;

  _TS_Doc doc(buf);
  std::vector<std::pair<U32, U32>> bytes;
  _TS_CollectCaptures(*this, names, ts_tree_root_node(tree), 0, _TS_Text::Whole(doc), range_start, range_end, bytes);

  // A byte of the range as a cursor: its line, and the characters before it there.
  auto cursor_at = [&](U32 byte) -> BufferCurs {
    int i = (int)(std::upper_bound(starts.begin(), starts.end(), byte) - starts.begin()) - 1;
    const std::string &data = buf.lines[line_from + i].data;
    U32 in_line = std::min<U32>(byte - starts[i], (U32)data.size());
    int column = 0;
    for (U32 b = 0; b < in_line; b++) column += ((unsigned char)data[b] & 0xC0) != 0x80;
    return {line_from + i, column};
  };
  for (auto [start, end] : bytes) ranges.push_back({cursor_at(start), cursor_at(end)});
  return ranges;
}
