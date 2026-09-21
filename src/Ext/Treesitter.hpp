#pragma once

#include "Basics/Box.hpp"
#include "Ext/HighlightScopes.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEdit.hpp"
#include "TextEngine/TextEngine.hpp"
#include "tree_sitter/api.h"
#include <string_view>
#include <vector>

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
    JSON,
    TOML,
    ASTRO,
    CSS,
    SCSS,
    MARKDOWN,
    MARKDOWN_INLINE
  };

  // What the app knows about one language: how to parse it, how to highlight it,
  // and which files it is for. The table itself is in Treesitter.cpp; see the
  // comment in CMakeLists.txt for everything a new language needs.
  struct LanguageInfo
  {
    Language language;
    std::string_view name;
    const TSLanguage *(*grammar)(void);
    std::string_view query_dir;                  // extensions/treesitter/<query_dir>/highlights.scm
    std::vector<std::string_view> extensions;    // empty: never picked by file name
  };

  static auto Languages() -> const std::vector<LanguageInfo> &;
  static auto FindLanguage(Language lang) -> const LanguageInfo *;

  TSParser *parser;
  TSQuery *query;
  TSTree *tree = nullptr;
  std::vector<TextLine> lines;

  // Highlight code embedded in this language (Astro files: TypeScript in the
  // frontmatter and <script> tags, CSS or SCSS in <style> tags). Null for every
  // other language.
  Box<TreeSitter> injected;
  Box<TreeSitter> injected_style;
  Box<TreeSitter> injected_scss;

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
