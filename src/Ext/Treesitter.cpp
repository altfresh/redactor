#include "Treesitter.hpp"
#include "Basics/Paths.hpp"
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


static
auto _TS_TypeToColor(const TreeSitter &/*ts*/, const HighlightScopes &hl, std::string_view node_type) -> Rgba
{
  std::string scope = "editor.scope."+std::string(node_type);
  Rgba default_color = hl.GetOr(hl.Map("ui.text"), { 0xCCCCCCFF }).color;

  return hl.GetOr(hl.Map(scope), { default_color }).color;
}

static bool _TS_EvalPredicates(const TSQuery *query, const TSQueryMatch &match, std::string_view data, std::string_view *fixed_language);

// Paints every capture of `query` over `root` into `seg`, shifted by `offset` bytes
// (non-zero when `root` is a slice of the document). `data` is the text `root` was
// parsed from, for predicates like (#match? @type "^[A-Z]") that look at it.
//
// Where captures overlap, the later pattern in the query wins: highlights.scm files
// put a general pattern like (identifier) @variable first and more specific ones
// (function names, calls) after it. Matches come back ordered by where they start,
// so painting them as they come let the general match, starting at the name,
// override a specific one starting earlier (at `def`/`function`).
static void _TS_PaintCaptures(TSQuery *query, const HighlightScopes &hl, Rgba default_color, Segmenter &seg, TSNode root, U32 offset, std::string_view data)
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

  TSQueryCursor *query_cursor = ts_query_cursor_new();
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

      paints.push_back({
        offset + ts_node_start_byte(match.captures[i].node),
        offset + ts_node_end_byte(match.captures[i].node),
        *color,
        match.pattern_index
      });
    }
  }
  ts_query_cursor_delete(query_cursor);

  // Stable: within one pattern, matches keep their document order.
  std::stable_sort(paints.begin(), paints.end(),
                   [](const CapturePaint &a, const CapturePaint &b) { return a.pattern < b.pattern; });
  for (const CapturePaint &p : paints) {
    seg.Paint(p.start, p.end, p.color);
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

static std::string_view _TS_NodeText(TSNode node, std::string_view data)
{
  U32 start = ts_node_start_byte(node);
  U32 end   = ts_node_end_byte(node);
  if (start >= end || end > data.size()) return {};
  return data.substr(start, end - start);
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
static bool _TS_EvalPredicates(const TSQuery *query, const TSQueryMatch &match, std::string_view data, std::string_view *fixed_language)
{
  U32 step_count;
  const TSQueryPredicateStep *steps = ts_query_predicates_for_pattern(query, match.pattern_index, &step_count);

  // The text an argument stands for; false if it names a capture this match doesn't have.
  auto arg_text = [&](const TSQueryPredicateStep &step, std::string_view &out) {
    if (step.type == TSQueryPredicateStepTypeString) {
      out = _TS_StringValue(query, step.value_id);
      return true;
    }
    for (U32 i = 0; i < match.capture_count; i++) {
      if (match.captures[i].index == step.value_id) {
        out = _TS_NodeText(match.captures[i].node, data);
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
      bool equal = arg_text(steps[i + 1], a) && arg_text(steps[i + 2], b) && a == b;
      if ((name == "eq?") != equal) return false;
    } else if ((name == "match?" || name == "not-match?") && argc == 2 &&
               steps[i + 2].type == TSQueryPredicateStepTypeString) {
      std::string_view text;
      const std::regex *regex = _TS_Regex(_TS_StringValue(query, steps[i + 2].value_id));
      bool found = arg_text(steps[i + 1], text) && regex && std::regex_search(text.begin(), text.end(), *regex);
      if ((name == "match?") != found) return false;
    } else if ((name == "any-of?" || name == "not-any-of?") && argc >= 2) {
      std::string_view text;
      bool any = false;
      if (arg_text(steps[i + 1], text)) {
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
static void _TS_CollectInjections(const TreeSitter &ts, std::string_view data, TSNode root, std::vector<_TS_Injection> &out)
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

  TSQueryCursor *cursor = ts_query_cursor_new();
  ts_query_cursor_exec(cursor, query, root);
  TSQueryMatch match;
  while (ts_query_cursor_next_match(cursor, &match)) {
    std::string_view language_name;
    if (!_TS_EvalPredicates(query, match, data, &language_name)) continue;

    TSNode content = {};
    bool has_content = false;
    bool from_capture = false;
    for (U32 i = 0; i < match.capture_count; i++) {
      if (match.captures[i].index == content_id) {
        content = match.captures[i].node;
        has_content = true;
      } else if (match.captures[i].index == language_id) {
        language_name = _TS_NodeText(match.captures[i].node, data);
        from_capture = true;
      }
    }
    if (!has_content) continue;

    const TreeSitter::LanguageInfo *language = TreeSitter::FindLanguageByName(language_name);
    if (!language) continue;

    U32 start = ts_node_start_byte(content);
    U32 end   = ts_node_end_byte(content);
    if (start >= end || end > data.size()) continue;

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
  ts_query_cursor_delete(cursor);
}

// Parses each injected range with its own language and paints the captures over the
// outer ones, so the two share one Segmenter and no line has to be split. `data` is the
// text `tree` was parsed from, which starts `offset` bytes into the document.
static void _TS_PaintInjections(const TreeSitter &ts, const HighlightScopes &hl, Rgba default_color, std::string_view data, Segmenter &seg, TSTree *tree, U32 offset)
{
  if (!ts.injection_query) return;

  std::vector<_TS_Injection> injections;
  _TS_CollectInjections(ts, data, ts_tree_root_node(tree), injections);

  for (const _TS_Injection &injection : injections) {
    TreeSitter *inner = ts.GetInjected(injection.language->language);
    std::string_view text = data.substr(injection.start, injection.end - injection.start);

    TSTree *inner_tree = ts_parser_parse_string(inner->parser, nullptr, text.data(), (U32)text.size());
    if (!inner_tree) continue;
    _TS_PaintCaptures(inner->query, hl, default_color, seg, ts_tree_root_node(inner_tree), offset + injection.start, text);
    _TS_PaintInjections(*inner, hl, default_color, text, seg, inner_tree, offset + injection.start);
    ts_tree_delete(inner_tree);
  }
}

auto _TS_Tokenize(const TreeSitter &ts, const HighlightScopes &hl, const Buffer &buf, std::string_view data, std::vector<TextLine> &lines, TSTree *tree) -> void
{
  Segmenter seg(data.size());
  Rgba default_color = hl.GetOr(hl.Map("ui.text"), { 0xCCCCCCFF }).color;

  _TS_PaintCaptures(ts.query, hl, default_color, seg, ts_tree_root_node(tree), 0, data);
  _TS_PaintInjections(ts, hl, default_color, data, seg, tree, 0);

  lines.clear();
  std::vector<Segmenter::Segment> segmenter_segments = seg.GetSegments();

  BufferByteIter bit{};

  lines.push_back({});

  for (auto &segment : segmenter_segments) {
    if (segment.id == 0) {
      segment.id = default_color;
    }

    BufferCurs from = bit.cursor;
    for (UZ i=0; i<segment.size; i++)
      buf.NextByteIter(bit);
    BufferCurs to = bit.cursor;

    BufferRangeIter bri({from, to}, buf);
    while (bri.Going()) {
      lines[lines.size()-1].segments.push_back(TextSeg{
        .range = bri.Next(),
        .color = Rgba(segment.id),
      });
      if (bri.Going()) {
        lines.push_back({});
      }
    }
  }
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

  parser = ts_parser_new();
  ts_parser_set_language(parser, info->grammar());

  std::string dir = "../extensions/treesitter/" + std::string(info->query_dir);

  auto file = _TS_ReadBundledFile(dir + "/highlights.scm");
  if (!file.has_value()) {
    Doctor::Fatal("Failed to open highlighter scheme");
  }

  U32 query_error_offset;
  TSQueryError query_error;
  this->query = ts_query_new(ts_parser_language(parser), file->c_str(), file->size(), &query_error_offset, &query_error);
  if (this->query == nullptr) {
    Doctor::Fatal("Query parsing error: %s %d:%d\n", file->c_str()+query_error_offset, query_error_offset, query_error);
  }

  // Optional: which parts of a document another language highlights. A broken one
  // is logged rather than fatal, so it can't stop a file from opening.
  if (injection_depth < MAX_INJECTION_DEPTH) {
    auto injections = _TS_ReadBundledFile(dir + "/injections.scm");
    if (injections.has_value()) {
      this->injection_query = ts_query_new(ts_parser_language(parser), injections->c_str(), injections->size(), &query_error_offset, &query_error);
      if (this->injection_query == nullptr) {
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

TreeSitter::~TreeSitter()
{
  if (tree) {
    ts_tree_delete(tree);
    tree = nullptr;
  }
  if (injection_query) ts_query_delete(injection_query);
  ts_query_delete(query);
  ts_parser_delete(parser);
}

auto TreeSitter::Reparse(const HighlightScopes &hl, const Buffer &buf) -> void
{
  std::string buf_data = buf.GetRange(buf.GetWholeRange());

  if (tree) {
    ts_tree_delete(tree);
    tree = nullptr;
  }

  tree = ts_parser_parse_string(parser, NULL, buf_data.data(), buf_data.size());
  if (tree) {
    _TS_Tokenize(*this, hl, buf, buf_data, lines, tree);
  }
}

auto TreeSitter::Edit(const HighlightScopes &hl, const Buffer &buf, const TextEdit &edit) -> void
{
  if (!tree) {
    Reparse(hl, buf);
    return;
  }

  TSInputEdit ts_edit;
  
  if (edit.kind == TextEdit::Kind::INSERT) {
    uint32_t start_byte = (uint32_t)buf.CursorToByteOffset(edit.range.from);
    uint32_t new_end_byte = (uint32_t)buf.CursorToByteOffset(edit.range.to);

    ts_edit.start_byte = start_byte;
    ts_edit.old_end_byte = start_byte;
    ts_edit.new_end_byte = new_end_byte;
    
    ts_edit.start_point = { (uint32_t)edit.range.from.line, (uint32_t)edit.range.from.column };
    ts_edit.old_end_point = ts_edit.start_point;
    ts_edit.new_end_point = { (uint32_t)edit.range.to.line, (uint32_t)edit.range.to.column };
  } else {
    // REMOVE
    uint32_t start_byte = (uint32_t)buf.CursorToByteOffset(edit.range.from);
    
    ts_edit.start_byte = start_byte;
    ts_edit.old_end_byte = start_byte + (uint32_t)edit.value.size();
    ts_edit.new_end_byte = start_byte;
    
    ts_edit.start_point = { (uint32_t)edit.range.from.line, (uint32_t)edit.range.from.column };
    ts_edit.old_end_point = { (uint32_t)edit.range.to.line, (uint32_t)edit.range.to.column };
    ts_edit.new_end_point = ts_edit.start_point;
  }

  ts_tree_edit(tree, &ts_edit);

  std::string buf_data = buf.GetRange(buf.GetWholeRange());
  TSTree *new_tree = ts_parser_parse_string(parser, tree, buf_data.data(), buf_data.size());
  
  if (new_tree) {
    ts_tree_delete(tree);
    tree = new_tree;
    _TS_Tokenize(*this, hl, buf, buf_data, lines, tree);
  } else {
    Reparse(hl, buf);
  }
}

auto TreeSitter::GetSegments() const -> const std::vector<TextLine> &
{
  return this->lines;
}

// Walk a TSNode tree, collecting all nodes whose type == "inline"
static void _TS_CollectInlineNodes(TSNode node, std::vector<TSNode> &out)
{
  const char *type = ts_node_type(node);
  if (strcmp(type, "inline") == 0) {
    out.push_back(node);
    return; // don't recurse into inline (all children are inline content)
  }
  uint32_t count = ts_node_child_count(node);
  for (uint32_t i = 0; i < count; i++) {
    _TS_CollectInlineNodes(ts_node_child(node, i), out);
  }
}

// Overlay inline highlights onto the block-level lines array.
// For each segment in `lines`, if it falls within an inline byte range and
// the inline parser gives it a more specific color, replace the segment's color.
auto TreeSitter::MergeInlineHighlights(const HighlightScopes &hl, const Buffer &buf, TreeSitter &inline_ts) -> void
{
  if (!tree) return;

  std::string buf_data = buf.GetRange(buf.GetWholeRange());

  // 1. Collect all inline nodes from the block tree
  std::vector<TSNode> inline_nodes;
  _TS_CollectInlineNodes(ts_tree_root_node(tree), inline_nodes);

  // 2. For each inline node: parse its text with the inline parser,
  //    run highlights query, map captures back to absolute byte offsets,
  //    and overlay into lines.
  for (const TSNode &inode : inline_nodes) {
    uint32_t start_byte = ts_node_start_byte(inode);
    uint32_t end_byte   = ts_node_end_byte(inode);
    if (start_byte >= end_byte) continue;

    std::string_view inline_text(buf_data.data() + start_byte, end_byte - start_byte);

    // Parse the inline substring
    TSTree *itree = ts_parser_parse_string(inline_ts.parser, nullptr,
                                           inline_text.data(), (uint32_t)inline_text.size());
    if (!itree) continue;

    // Build a Segmenter over just this inline range
    uint32_t len = end_byte - start_byte;
    Segmenter seg(len);

    TSQueryCursor *qc = ts_query_cursor_new();
    ts_query_cursor_exec(qc, inline_ts.query, ts_tree_root_node(itree));
    TSQueryMatch match;
    while (ts_query_cursor_next_match(qc, &match)) {
      for (uint32_t i = 0; i < match.capture_count; i++) {
        U32 name_len;
        auto name = ts_query_capture_name_for_id(inline_ts.query, match.captures[i].index, &name_len);
        Rgba color = _TS_TypeToColor(inline_ts, hl, {name, name_len});
        uint32_t nb = ts_node_start_byte(match.captures[i].node);
        uint32_t ne = ts_node_end_byte(match.captures[i].node);
        if (ne > len) ne = len;
        seg.Paint(nb, ne, (U64)color);
      }
    }
    ts_query_cursor_delete(qc);
    ts_tree_delete(itree);

    // Now walk the segmenter result and overlay onto `lines`
    // We convert local byte offsets → absolute byte offset → BufferCurs
    std::vector<Segmenter::Segment> segs = seg.GetSegments();
    uint32_t local_byte = 0;
    for (auto &s : segs) {
      if (s.id == 0) { local_byte += (uint32_t)s.size; continue; } // default color, skip

      uint32_t abs_start = start_byte + local_byte;
      uint32_t abs_end   = abs_start + (uint32_t)s.size;
      Rgba color = Rgba(s.id);

      // Convert abs bytes → BufferCurs via buf helper
      BufferCurs from_c = buf.ByteOffsetToCursor(abs_start);
      BufferCurs to_c   = buf.ByteOffsetToCursor(abs_end);

      // Overlay: recolor the columns [from_c, to_c) of `lines`, splitting the
      // segments it cuts through so the parts outside it keep their color
      for (int li = from_c.line; li <= to_c.line && li < (int)lines.size(); li++) {
        int ov_from = (li == from_c.line) ? from_c.column : 0;
        int ov_to   = (li == to_c.line)   ? to_c.column   : (int)buf.lines[li].length;
        if (ov_from >= ov_to) continue;

        std::vector<TextSeg> split;
        for (const auto &seg_entry : lines[li].segments) {
          int sr_from = seg_entry.range.from.column;
          int sr_to   = seg_entry.range.to.column;
          if (sr_to <= ov_from || sr_from >= ov_to) {
            split.push_back(seg_entry);
            continue;
          }
          int cut_from = std::max(sr_from, ov_from);
          int cut_to   = std::min(sr_to, ov_to);
          if (sr_from < cut_from) split.push_back({{{li, sr_from}, {li, cut_from}}, seg_entry.color});
          split.push_back({{{li, cut_from}, {li, cut_to}}, color});
          if (cut_to < sr_to) split.push_back({{{li, cut_to}, {li, sr_to}}, seg_entry.color});
        }
        lines[li].segments = std::move(split);
      }
      local_byte += (uint32_t)s.size;
    }
  }
}

