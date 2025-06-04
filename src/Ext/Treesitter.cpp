#include "Treesitter.hpp"
#include "TextEngine/Buffer.hpp"
#include "tree_sitter/api.h"

extern "C" 
const TSLanguage *tree_sitter_cpp(void);

auto TypeToColor(const char *Type) -> rgba
{
    rgba Color = 0xFFFFFFFF;

    auto Choose = [&](const char *S, rgba C){
        if (strcmp(Type, S) == 0) {
            Color = C;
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

    return Color;
}

auto ConsTokenListRec(token_list_cons &Cons, TSNode Node) -> void
{
    if (ts_node_child_count(Node) > 0) {
        for (I32 i = 0; i < ts_node_child_count(Node); i++) {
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
        {
            text_seg *Last = Cons.Segs.List.Get(Cons.Segs.List.Count()-1);
            buffer_range Range = {Last->Range.To, Token.Range.From};

            if (!buffer::RangeEmpty(Range)) {
                // HACK!
                if (Range.From.Line != Range.To.Line) {
                    Range.From.Line = Range.To.Line;
                    Range.From.Column = 0;
                    Cons.Segs.List.Append({Range, 0xFFFFFFFF});
                } else {
                    Cons.Segs.List.Append({Range, 0xFFFFFFFF});
                }
            }
        }

        Cons.Segs.List.Append(Token);
    }
}

auto ConsCreate(token_list_cons &Cons) -> void
{
    Cons.Segs.List = Vec<text_seg>::Create();
}

auto ConsReset(token_list_cons &Cons) -> void
{
    Cons.Segs.List.Reset();
}

auto ConsTokenize(token_list_cons &Cons, TSTree *Tree) -> void
{
    ConsReset(Cons);
    Cons.Segs.List.Append({});
    ConsTokenListRec(Cons, ts_tree_root_node(Tree));
}

auto tree_sitter::Create() -> tree_sitter
{
    tree_sitter Result = {};
    ConsCreate(Result.Cons);
    Result.Parser = ts_parser_new();
    ts_parser_set_language(Result.Parser, tree_sitter_cpp());
    return Result;
}

auto tree_sitter::Parse(Str Buf) -> text_segs*
{
    TSTree *Tree = ts_parser_parse_string(Parser, NULL, (char*)Buf.data, Buf.size);
    ConsTokenize(Cons, Tree);
    ts_tree_delete(Tree);
    return &Cons.Segs;
}

auto tree_sitter::Destroy() -> void
{
    ts_parser_delete(Parser);
}

