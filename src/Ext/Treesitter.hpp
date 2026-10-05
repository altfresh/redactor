#pragma once

#include "Basics/Box.hpp"
#include "Ext/HighlightScopes.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEdit.hpp"
#include "TextEngine/TextEngine.hpp"
#include "tree_sitter/api.h"
#include <string_view>
#include <unordered_map>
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
    BASH,
    RUST,
    GO,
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
  static auto FindLanguageByName(std::string_view name) -> const LanguageInfo *;
  // The language a markdown code fence's tag names ("cpp", "py", "c++",
  // "typescript title=x"...), by name or file extension; NONE if unknown.
  static auto FindLanguageForFence(std::string_view tag) -> Language;

  TSParser *parser;
  TSQuery *query;
  TSTree *tree = nullptr;
  std::vector<TextLine> lines;

  // extensions/treesitter/<language>/injections.scm says which parts of a document
  // another language highlights (the TypeScript in an Astro file's frontmatter, say).
  // Null when the language has no such file. Each injected language gets a parser of
  // its own, created the first time a document needs it.
  TSQuery *injection_query = nullptr;
  int injection_depth;
  mutable std::unordered_map<Language, Box<TreeSitter>> injected;
  auto GetInjected(Language lang) const -> TreeSitter *;

  TreeSitter(const TreeSitter &other) = delete;

  TreeSitter(Language lang, int injection_depth = 0);
  ~TreeSitter();
  auto Edit(const HighlightScopes &hl, const Buffer &buf, const TextEdit &edit) -> void;
  auto Reparse(const HighlightScopes &hl, const Buffer &buf) -> void;
  auto GetSegments() const -> const std::vector<TextLine> &;

  // For MARKDOWN: walk block tree for `inline` nodes, parse each with the
  // inline parser, and overlay those captures onto `lines`.
  auto MergeInlineHighlights(const HighlightScopes &hl, const Buffer &buf, TreeSitter &inline_ts) -> void;
};
