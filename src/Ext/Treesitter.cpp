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

extern "C" 
const TSLanguage *tree_sitter_cpp(void);
extern "C" 
const TSLanguage *tree_sitter_markdown(void);
extern "C"
const TSLanguage *tree_sitter_markdown_inline(void);
extern "C"
const TSLanguage *tree_sitter_html(void);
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


static
auto _TS_TypeToColor(const TreeSitter &ts, const HighlightScopes &hl, std::string_view node_type) -> Rgba
{
  std::string scope = "editor.scope."+std::string(node_type);
  Rgba default_color = hl.GetOr(hl.Map("ui.text"), { 0xCCCCCCFF }).color;

  return hl.GetOr(hl.Map(scope), { default_color }).color;
}

// Paints every capture of `query` over `root` into `seg`, shifted by `offset` bytes
// (non-zero when `root` is a slice of the document).
static void _TS_PaintCaptures(TSQuery *query, const HighlightScopes &hl, Rgba default_color, Segmenter &seg, TSNode root, U32 offset)
{
  TSQueryCursor *query_cursor = ts_query_cursor_new();
  ts_query_cursor_exec(query_cursor, query, root);
  TSQueryMatch match;
  while (ts_query_cursor_next_match(query_cursor, &match)) {
    for (uint32_t i=0; i<match.capture_count; i++) {
      U32 length;
      auto name = ts_query_capture_name_for_id(query, match.captures[i].index, &length);
      std::string scope = "editor.scope." + std::string(name, length);
      auto map_id = hl.Map(scope);
      if (map_id == 0) continue;

      seg.Paint(
        offset + ts_node_start_byte(match.captures[i].node),
        offset + ts_node_end_byte(match.captures[i].node),
        hl.GetOr(map_id, { default_color }).color
      );
    }
  }
  ts_query_cursor_delete(query_cursor);
}

// A range of the document that another language highlights.
struct _TS_Injection
{
  TSNode node;
  TreeSitter *inner;
};

static std::string_view _TS_NodeText(TSNode node, std::string_view data)
{
  U32 start = ts_node_start_byte(node);
  U32 end   = ts_node_end_byte(node);
  if (start >= end || end > data.size()) return {};
  return data.substr(start, end - start);
}

static TSNode _TS_ChildOfType(TSNode node, const char *type)
{
  uint32_t count = ts_node_child_count(node);
  for (uint32_t i = 0; i < count; i++) {
    TSNode child = ts_node_child(node, i);
    if (strcmp(ts_node_type(child), type) == 0) return child;
  }
  return {};
}

// Whether a <style> element says lang="scss".
static bool _TS_StyleIsScss(TSNode style, std::string_view data)
{
  TSNode start_tag = _TS_ChildOfType(style, "start_tag");
  if (ts_node_is_null(start_tag)) return false;

  uint32_t count = ts_node_child_count(start_tag);
  for (uint32_t i = 0; i < count; i++) {
    TSNode attr = ts_node_child(start_tag, i);
    if (strcmp(ts_node_type(attr), "attribute") != 0) continue;

    TSNode name = _TS_ChildOfType(attr, "attribute_name");
    if (ts_node_is_null(name) || _TS_NodeText(name, data) != "lang") continue;

    // lang="scss" (quoted) or lang=scss
    TSNode value_parent = _TS_ChildOfType(attr, "quoted_attribute_value");
    TSNode value = _TS_ChildOfType(ts_node_is_null(value_parent) ? attr : value_parent, "attribute_value");
    return !ts_node_is_null(value) && _TS_NodeText(value, data) == "scss";
  }
  return false;
}

// Finds the code embedded in the document: the TypeScript between Astro's
// frontmatter fences and inside <script> tags, and the CSS (or SCSS) inside <style> tags.
static void _TS_CollectInjections(const TreeSitter &ts, std::string_view data, TSNode node, std::vector<_TS_Injection> &out)
{
  const char *type = ts_node_type(node);
  if (strcmp(type, "frontmatter_js_block") == 0) {
    out.push_back({node, ts.injected.get()});
    return;
  }
  if (strcmp(type, "raw_text") == 0) {
    TSNode parent = ts_node_parent(node);
    if (!ts_node_is_null(parent)) {
      const char *parent_type = ts_node_type(parent);
      if (strcmp(parent_type, "script_element") == 0) {
        out.push_back({node, ts.injected.get()});
      } else if (strcmp(parent_type, "style_element") == 0) {
        out.push_back({node, _TS_StyleIsScss(parent, data) ? ts.injected_scss.get() : ts.injected_style.get()});
      }
    }
    return;
  }
  uint32_t count = ts_node_child_count(node);
  for (uint32_t i = 0; i < count; i++) {
    _TS_CollectInjections(ts, data, ts_node_child(node, i), out);
  }
}

// Parses each injected range with its own language and paints the captures over
// the outer ones, so the two share one Segmenter and no line has to be split.
static void _TS_PaintInjections(const TreeSitter &ts, const HighlightScopes &hl, Rgba default_color, std::string_view data, Segmenter &seg, TSTree *tree)
{
  if (!ts.injected && !ts.injected_style) return;

  std::vector<_TS_Injection> injections;
  _TS_CollectInjections(ts, data, ts_tree_root_node(tree), injections);

  for (const _TS_Injection &injection : injections) {
    if (!injection.inner) continue;
    U32 start = ts_node_start_byte(injection.node);
    U32 end   = ts_node_end_byte(injection.node);
    if (start >= end || end > data.size()) continue;

    TSTree *inner_tree = ts_parser_parse_string(injection.inner->parser, nullptr, data.data() + start, end - start);
    if (!inner_tree) continue;
    _TS_PaintCaptures(injection.inner->query, hl, default_color, seg, ts_tree_root_node(inner_tree), start);
    ts_tree_delete(inner_tree);
  }
}

auto _TS_Tokenize(const TreeSitter &ts, const HighlightScopes &hl, const Buffer &buf, std::string_view data, std::vector<TextLine> &lines, TSTree *tree) -> void
{
  Segmenter seg(data.size());
  Rgba default_color = hl.GetOr(hl.Map("ui.text"), { 0xCCCCCCFF }).color;

  _TS_PaintCaptures(ts.query, hl, default_color, seg, ts_tree_root_node(tree), 0);
  _TS_PaintInjections(ts, hl, default_color, data, seg, tree);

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
    {Language::JSTS,            "typescript",      tree_sitter_cpp,             "cpp",             {".ts", ".js", ".tsx", ".jsx", ".mts", ".mjs"}},
    {Language::HTML,            "html",            tree_sitter_html,            "html",            {".html", ".htm"}},
    {Language::PYTHON,          "python",          tree_sitter_python,          "python",          {".py", ".pyw", ".pyi"}},
    {Language::PHP,             "php",             tree_sitter_php,             "php",             {".php", ".phtml", ".php3", ".php4", ".php5", ".php7", ".php8", ".phps"}},
    {Language::SQL,             "sql",             tree_sitter_sql,             "sql",             {".sql"}},
    {Language::JSON,            "json",            tree_sitter_json,            "json",            {".json", ".jsonc"}},
    {Language::TOML,            "toml",            tree_sitter_toml,            "toml",            {".toml"}},
    {Language::ASTRO,           "astro",           tree_sitter_astro,           "astro",           {".astro"}},
    {Language::CSS,             "css",             tree_sitter_css,             "css",             {".css"}},
    {Language::SCSS,            "scss",            tree_sitter_scss,            "scss",            {".scss"}},
    {Language::MARKDOWN,        "markdown",        tree_sitter_markdown,        "markdown",        {".md", ".markdown"}},
    {Language::MARKDOWN_INLINE, "markdown-inline", tree_sitter_markdown_inline, "markdown-inline", {}},
  };
  return languages;
}

auto TreeSitter::FindLanguage(Language lang) -> const LanguageInfo *
{
  for (const LanguageInfo &info : Languages()) {
    if (info.language == lang) return &info;
  }
  return nullptr;
}

TreeSitter::TreeSitter(Language lang) {
  trace_log("Init treesitter");

  // Anything without a row (Language::NONE) is treated as markdown.
  const LanguageInfo *info = FindLanguage(lang);
  if (!info) info = FindLanguage(Language::MARKDOWN);

  parser = ts_parser_new();
  ts_parser_set_language(parser, info->grammar());

  std::string path_storage = "../extensions/treesitter/" + std::string(info->query_dir) + "/highlights.scm";
  std::string_view path = path_storage;

  // Look for it in the resource root first, like every other bundled file, so this
  // works wherever the app was launched from and in the web build's virtual
  // filesystem; the cwd-relative guesses below stay as fallbacks.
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
  if (!file.has_value()) {
    Doctor::Fatal("Failed to open highlighter scheme");
  }

  if (lang == Language::ASTRO) {
    injected = Box<TreeSitter>::Make(Language::JSTS);
    injected_style = Box<TreeSitter>::Make(Language::CSS);
    injected_scss = Box<TreeSitter>::Make(Language::SCSS);
  }

  U32 query_error_offset;
  TSQueryError query_error;
  this->query = ts_query_new(ts_parser_language(parser), file->c_str(), file->size(), &query_error_offset, &query_error);
  if (this->query == nullptr) {
    Doctor::Fatal("Query parsing error: %s %d:%d\n", file->c_str()+query_error_offset, query_error_offset, query_error);
  }
}

TreeSitter::~TreeSitter()
{
  if (tree) {
    ts_tree_delete(tree);
    tree = nullptr;
  }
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

      // Overlay: find segments in `lines` in the range [from_c, to_c) and recolor
      for (int li = from_c.line; li <= to_c.line && li < (int)lines.size(); li++) {
        auto &line_segs = lines[li].segments;
        for (auto &seg_entry : line_segs) {
          int sr_from = seg_entry.range.from.column;
          int sr_to   = seg_entry.range.to.column;
          int ov_from = (li == from_c.line) ? from_c.column : 0;
          int ov_to   = (li == to_c.line)   ? to_c.column   : (int)buf.lines[li].length;
          if (sr_to > ov_from && sr_from < ov_to) {
            seg_entry.color = color;
          }
        }
      }
      local_byte += (uint32_t)s.size;
    }
  }
}

