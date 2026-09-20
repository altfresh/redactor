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


static
auto _TS_TypeToColor(const TreeSitter &ts, const HighlightScopes &hl, std::string_view node_type) -> Rgba
{
  std::string scope = "editor.scope."+std::string(node_type);
  Rgba default_color = hl.GetOr(hl.Map("ui.text"), { 0xCCCCCCFF }).color;

  return hl.GetOr(hl.Map(scope), { default_color }).color;
}

auto _TS_Tokenize(const TreeSitter &ts, const HighlightScopes &hl, const Buffer &buf, U64 size, std::vector<TextLine> &lines, TSTree *tree) -> void
{
  Segmenter seg(size);
  Rgba default_color = hl.GetOr(hl.Map("ui.text"), { 0xCCCCCCFF }).color;

  TSQueryCursor *query_cursor = ts_query_cursor_new();
  ts_query_cursor_exec(query_cursor, ts.query, ts_tree_root_node(tree));
  TSQueryMatch match;
  while (ts_query_cursor_next_match(query_cursor, &match)) {
    for (uint32_t i=0; i<match.capture_count; i++) {
      U32 length;
      auto name = ts_query_capture_name_for_id(ts.query, match.captures[i].index, &length);
      std::string scope = "editor.scope." + std::string(name, length);
      auto map_id = hl.Map(scope);
      if (map_id == 0) continue;

      seg.Paint(
        ts_node_start_byte(match.captures[i].node),
        ts_node_end_byte(match.captures[i].node),
        hl.GetOr(map_id, { default_color }).color
      );
    }
  }
  ts_query_cursor_delete(query_cursor);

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

TreeSitter::TreeSitter(Language lang) {
  trace_log("Init treesitter");
  std::string_view path;

  parser = ts_parser_new();
  switch (lang) {
    case Language::CPP:
    case Language::JSTS:
      path = "../extensions/treesitter/cpp/highlights.scm";
      ts_parser_set_language(parser, tree_sitter_cpp());
      break;
    case Language::MARKDOWN:
      path = "../extensions/treesitter/markdown/highlights.scm";  
      ts_parser_set_language(parser, tree_sitter_markdown());
      break;
    case Language::MARKDOWN_INLINE:
      path = "../extensions/treesitter/markdown-inline/highlights.scm";
      ts_parser_set_language(parser, tree_sitter_markdown_inline());
      break;
    case Language::HTML:
      path = "../extensions/treesitter/html/highlights.scm";  
      ts_parser_set_language(parser, tree_sitter_html());
      break;
    case Language::PYTHON:
      path = "../extensions/treesitter/python/highlights.scm";
      ts_parser_set_language(parser, tree_sitter_python());
      break;
    case Language::PHP:
      path = "../extensions/treesitter/php/highlights.scm";
      ts_parser_set_language(parser, tree_sitter_php());
      break;
    case Language::SQL:
      path = "../extensions/treesitter/sql/highlights.scm";
      ts_parser_set_language(parser, tree_sitter_sql());
      break;
    default:
      path = "../extensions/treesitter/markdown/highlights.scm";  
      ts_parser_set_language(parser, tree_sitter_markdown());
      break;
  }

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
    _TS_Tokenize(*this, hl, buf, buf_data.size(), lines, tree);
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
    _TS_Tokenize(*this, hl, buf, buf_data.size(), lines, tree);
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

