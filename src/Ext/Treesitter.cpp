#include "Treesitter.hpp"
#include "LSP/LspClient.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEngine.hpp"
#include "tree_sitter/api.h"

extern "C" 
const TSLanguage *tree_sitter_cpp(void);

auto TypeToColor(const char *type) -> Rgba
{
  Rgba colors = 0xFFFFFFFF;

  auto Choose = [&](const char *s, Rgba c){
    if (strcmp(type, s) == 0) {
      colors = c;
      return true;
    }
    return false;
  };

  Choose("primitive_type", 0x7777FFFF) ||
  Choose("type_identifier", 0x7777FFFF) || 
  Choose("identifier", 0xBBBBBBFF) ||
  Choose("\"", 0xFFFFBBFF) ||
  Choose("string_content", 0xEEEEBBFF) ||
  Choose("number_literal", 0x77FFFFFF) ||
  Choose("const", 0xFF77FFFF) || 
  Choose("for", 0xFF77FFFF) || 
  Choose("typedef", 0xFF77FFFF) || 
  Choose("struct", 0xFF77FFFF) || 
  Choose("comment", 0x888888FF) ||
  Choose("#define", 0xFFAAFFFF) ||
  Choose("#include", 0xFFAAFFFF);

  return colors;
}

auto ConsTokenListRec(TokenListCons &cons, TSNode node) -> void
{
  if (ts_node_child_count(node) > 0) {
    for (I32 i = 0; i < ts_node_child_count(node); i++) {
      ConsTokenListRec(cons, ts_node_child(node, i));
    }
  } else {
    TSPoint from = ts_node_start_point(node);
    TSPoint to = ts_node_end_point(node);

    TextSeg token = {};
    token.range.from.column = from.column;
    token.range.from.line = from.row;
    token.range.to.column = to.column;
    token.range.to.line = to.row;
    token.color = TypeToColor(ts_node_type(node));

    // Insert a blank before last one
    {
      TextSeg &last = cons.segs.list.Get(cons.segs.list.Count()-1);
      BufferRange range = {last.range.to, token.range.from};

      if (!Buffer::RangeEmpty(range)) {
        // HACK!
        if (range.from.line != range.to.line) {
          range.from.line = range.to.line;
          range.from.column = 0;
          cons.segs.list.Append({range, 0xFFFFFFFF});
        } else {
          cons.segs.list.Append({range, 0xFFFFFFFF});
        }
      }
    }

    cons.segs.list.Append(token);
  }
}

auto ConsCreate(TokenListCons &cons) -> void
{
  cons.segs.list = Vec<TextSeg>::Create();
}

auto ConsReset(TokenListCons &cons) -> void
{
  cons.segs.list.Reset();
}

auto ConsTokenize(TokenListCons &cons, TSTree *tree) -> void
{
  ConsReset(cons);
  cons.segs.list.Append({});
  ConsTokenListRec(cons, ts_tree_root_node(tree));
}

auto TreeSitter::Create(Str buf) -> TreeSitter
{
  TreeSitter result = {};
  ConsCreate(result.cons);
  result.parser = ts_parser_new();
  ts_parser_set_language(result.parser, tree_sitter_cpp());
  
  result.tree = ts_parser_parse_string(result.parser, NULL, (char*)buf.data, buf.size);
  ConsTokenize(result.cons, result.tree);

  return result;
}


auto TreeSitter::SubmitEdit(Str buf) -> TextSegs*
{
  ts_tree_delete(tree);
  tree = ts_parser_parse_string(parser, NULL, (char*)buf.data, buf.size);
  ConsTokenize(cons, tree);
  
  return &cons.segs;
}

auto TreeSitter::Destroy() -> void
{
  ts_tree_delete(tree);
  ts_parser_delete(parser);
}

