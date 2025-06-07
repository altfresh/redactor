#ifndef REDACTOR_EXT_TREESITTER_HPP
#define REDACTOR_EXT_TREESITTER_HPP

#include "Basics/Defines.hpp"
#include "TextEngine/TextEngine.hpp"
#include "tree_sitter/api.h"

struct TokenListCons
{
  TextSegs segs;
};

struct TreeSitter
{
  TSParser *parser;
  TokenListCons cons;

  static auto Create() -> TreeSitter;
  auto Parse(Str buf) -> TextSegs*;
  auto Destroy() -> void;
};

#endif
