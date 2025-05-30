#include "Treesitter.hpp"
#include "TextEngine/Buffer.hpp"
#include "tree_sitter/api.h"

extern "C" 
const TSLanguage *tree_sitter_cpp(void);

auto TypeToColor(const char *Type) -> rgba
{
    rgba Color = 0xFFFFFFFF;

    // printf("Met: %s\n", Type);

    auto Choose = [&](const char *S, rgba C){
        if (strcmp(Type, S) == 0) {
            Color = C;
            return true;
        }
        return false;
    };

    Choose("primitive_type", 0x7777FFFF) ||
    Choose("type_identifier", 0x7777FFFF);

    return Color;
}

auto ConsTokenListRec(token_list_cons &Cons, TSNode Node) -> void
{
    if (ts_node_child_count(Node) > 0) {
        for (i32 i = 0; i < ts_node_child_count(Node); i++) {
            ConsTokenListRec(Cons, ts_node_child(Node, i));
        }
    } else {


        TSPoint From = ts_node_start_point(Node);
        TSPoint To = ts_node_end_point(Node);

        text_seg Token = {};
        Token.Range.From.Column = From.column;
        Token.Range.From.Line = From.row;
        Token.Range.To.Column = To.column;
        Token.Range.To.Line = To.row;
        Token.Color = TypeToColor(ts_node_type(Node));

        // Insert a blank before last one
        if (Cons.Segs.List.Count() > 0) {
            text_seg *Last = Cons.Segs.List.Get(Cons.Segs.List.Count()-1);
            buffer_range Range = {Last->Range.To, Token.Range.From};

            if (!buffer::RangeEmpty(Range)) {
                Cons.Segs.List.Append({Range, 0xFFFFFFFF});
            }
        }

        Cons.Segs.List.Append(Token);
    }
}

auto ConsCreate(token_list_cons &Cons) -> void
{
    Cons.Segs.List = vec<text_seg>::Create();
}

auto ConsReset(token_list_cons &Cons) -> void
{
    Cons.Segs.List.Reset();
}

auto ConsTokenize(token_list_cons &Cons, TSTree *Tree) -> void
{
    ConsReset(Cons);
    ConsTokenListRec(Cons, ts_tree_root_node(Tree));
}

auto tree_sitter::Create() -> tree_sitter
{
    tree_sitter Result = {};
    ConsCreate(Result.Cons);
    return Result;
}

auto tree_sitter::Parse(str Buf) -> text_segs*
{
    Parser = ts_parser_new();
    ts_parser_set_language(Parser, tree_sitter_cpp());
    TSTree *Tree = ts_parser_parse_string(Parser, NULL, (char*)Buf.Data, Buf.Size);
    ConsTokenize(Cons, Tree);
    ts_tree_delete(Tree);
    ts_parser_delete(Parser);
    return &Cons.Segs;
}

auto tree_sitter::Destroy() -> void
{
}

