#pragma once

#include "Ext/HighlightScopes.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEdit.hpp"
#include "TextEngine/TextEngine.hpp"
#include "tree_sitter/api.h"

struct TreeSitter
{
  enum class Language
  {
    NONE,
    CPP,
    JSTS,
    HTML,
    PYTHON,
    PHP,
    SQL,
    MARKDOWN,
    MARKDOWN_INLINE
  };

  TSParser *parser;
  TSQuery *query;
  TSTree *tree = nullptr;
  std::vector<TextLine> lines;

  TreeSitter(const TreeSitter &other) = delete;

  TreeSitter(Language lang);
  ~TreeSitter();
  auto Edit(const HighlightScopes &hl, const Buffer &buf, const TextEdit &edit) -> void;
  auto Reparse(const HighlightScopes &hl, const Buffer &buf) -> void;
  auto GetSegments() const -> const std::vector<TextLine> &;

  // For MARKDOWN: walk block tree for `inline` nodes, parse each with the
  // inline parser, and overlay those captures onto `lines`.
  auto MergeInlineHighlights(const HighlightScopes &hl, const Buffer &buf, TreeSitter &inline_ts) -> void;
};
