#pragma once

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
  TSTree *tree;
  TokenListCons cons;

  static
  auto Create(Str buf) -> TreeSitter;
  /* TODO: for now */
  auto SubmitEdit(Str buf) -> TextSegs*;
  auto Destroy() -> void;
};
