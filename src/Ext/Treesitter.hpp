#ifndef REDACTOR_EXT_TREESITTER_HPP
#define REDACTOR_EXT_TREESITTER_HPP

#include "Basics/Defines.hpp"
#include "TextEngine/TextEngine.hpp"
#include "tree_sitter/api.h"

struct token_list_cons
{
    text_segs Segs;
};

struct tree_sitter
{
    TSParser *Parser;
    token_list_cons Cons;

    static auto Create() -> tree_sitter;
    auto Parse(Str Buf) -> text_segs*;
    auto Destroy() -> void;
};



#endif
