#include "Treesitter.hpp"
#include "Doctor/Doctor.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEngine.hpp"
#include "tree_sitter/api.h"

extern "C" 
const TSLanguage *tree_sitter_cpp(void);

static
auto _TS_TypeToColor(std::string_view t) -> Rgba
{
  Rgba colors = 0xFFFFFFFF;

  auto choose = [t, &colors](std::string_view s, Rgba c){
    if (t == s) {
      colors = c;
      return true;
    }
    return false;
  };

  choose("primitive_type", 0x7777FFFF) ||
  choose("type_identifier", 0x7777FFFF) || 
  choose("identifier", 0xBBBBBBFF) ||
  choose("\"", 0xFFFFBBFF) ||
  choose("string_content", 0xEEEEBBFF) ||
  choose("number_literal", 0x77FFFFFF) ||
  choose("const", 0xFF77FFFF) || 
  choose("for", 0xFF77FFFF) || 
  choose("typedef", 0xFF77FFFF) || 
  choose("struct", 0xFF77FFFF) || 
  choose("comment", 0x888888FF) ||
  choose("#define", 0xFFAAFFFF) ||
  choose("#include", 0xFFAAFFFF);

  return colors;
}

static
auto _TS_TokenizeRec(std::vector<TextSeg> &segs, TSNode node) -> void
{
  if (ts_node_child_count(node) > 0) {
    for (I32 i = 0; i < ts_node_child_count(node); i++) {
      _TS_TokenizeRec(segs, ts_node_child(node, i));
    }
  } else {
    TSPoint from = ts_node_start_point(node);
    TSPoint to = ts_node_end_point(node);

    TextSeg token = {};
    token.range.from.column = from.column;
    token.range.from.line = from.row;
    token.range.to.column = to.column;
    token.range.to.line = to.row;
    token.color = _TS_TypeToColor(ts_node_type(node));

    // Insert a blank before last one
    {
      TextSeg &last = segs.back();
      BufferRange range = {last.range.to, token.range.from};

      if (!Buffer::RangeEmpty(range)) {
        // HACK!
        if (range.from.line != range.to.line) {
          range.from.line = range.to.line;
          range.from.column = 0;
          segs.push_back({range, 0xFFFFFFFF});
        } else {
          segs.push_back({range, 0xFFFFFFFF});
        }
      }
    }

    segs.push_back(token);
  }
}

auto _TS_Tokenize(std::vector<TextSeg> &segs, TSTree *tree) -> void
{
  segs.clear();
  segs.push_back({});
  _TS_TokenizeRec(segs, ts_tree_root_node(tree));
}

TreeSitter::TreeSitter()
{
  parser = ts_parser_new();
  ts_parser_set_language(parser, tree_sitter_cpp());
}

TreeSitter::~TreeSitter()
{
  ts_parser_delete(parser);
}

auto TreeSitter::Edit(const Buffer &buf, const TextEdit &edit) -> void
{
  std::string buf_data = buf.GetRange(buf.GetWholeRange());

  TSTree *tree = ts_parser_parse_string(parser, NULL, buf_data.data(), buf_data.size());
  _TS_Tokenize(segs, tree);
  ts_tree_delete(tree);
}

auto TreeSitter::GetSegments() const -> const std::vector<TextSeg> &
{
  return this->segs;
}

