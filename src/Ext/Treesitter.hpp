#ifndef REDACTOR_EXT_TREESITTER_HPP
#define REDACTOR_EXT_TREESITTER_HPP

#include "Basics/Defines.hpp"
#include "LSP/LspClient.hpp"
#include "TextEngine/TextEngine.hpp"
#include "tree_sitter/api.h"

struct TokenListCons
{
  TextSegs segs;
};

struct TreeSitter
{
  TSParser *parser;
  TSTree *tree;
  TokenListCons cons;

  static
  auto Create(Str buf) -> TreeSitter;
  /* TODO: for now */
  auto SubmitEdit(Str buf) -> TextSegs*;
  auto Destroy() -> void;
};

#endif
