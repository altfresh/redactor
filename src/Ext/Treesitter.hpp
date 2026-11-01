#pragma once

#include "Basics/Box.hpp"
#include "Basics/Owned.hpp"
#include "Ext/HighlightScopes.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEdit.hpp"
#include "TextEngine/TextEngine.hpp"
#include "tree_sitter/api.h"
#include <string_view>
#include <unordered_map>
#include <vector>

using TsParser = Owned<TSParser *, ts_parser_delete>;
using TsQuery = Owned<TSQuery *, ts_query_delete>;

// RAII wrapper for TSTree
struct TsTree
{
  TSTree *ptr = nullptr;

  TsTree() = default;
  explicit TsTree(TSTree *p) : ptr(p) {}
  ~TsTree() { if (ptr) ts_tree_delete(ptr); }

  TsTree(const TsTree &) = delete;
  TsTree &operator=(const TsTree &) = delete;

  TsTree(TsTree &&other) noexcept : ptr(other.ptr) {
    other.ptr = nullptr;
  }
  TsTree &operator=(TsTree &&other) noexcept {
    if (this != &other) {
      if (ptr) ts_tree_delete(ptr);
      ptr = other.ptr;
      other.ptr = nullptr;
    }
    return *this;
  }

  TSTree *get() const { return ptr; }
  operator TSTree *() const { return ptr; }
  explicit operator bool() const { return ptr != nullptr; }

  TSTree *Release() {
    TSTree *p = ptr;
    ptr = nullptr;
    return p;
  }

  void Reset(TSTree *p = nullptr) {
    if (ptr) ts_tree_delete(ptr);
    ptr = p;
  }
};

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
    DIFF,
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

  TsParser parser;
  TsQuery query;
  TsTree tree;
  std::vector<TextLine> lines;

  // extensions/treesitter/<language>/injections.scm says which parts of a document
  // another language highlights (the TypeScript in an Astro file's frontmatter, say).
  // Null when the language has no such file. Each injected language gets a parser of
  // its own, created the first time a document needs it.
  TsQuery injection_query;
  int injection_depth;
  mutable std::unordered_map<Language, Box<TreeSitter>> injected;
  auto GetInjected(Language lang) const -> TreeSitter *;

  TreeSitter(const TreeSitter &other) = delete;

  TreeSitter(Language lang, int injection_depth = 0);
  auto Edit(const HighlightScopes &hl, const Buffer &buf, const TextEdit &edit) -> void;
  // What tree-sitter is told about an edit the buffer already holds.
  static auto InputEdit(const Buffer &buf, const TextEdit &edit) -> TSInputEdit;
  auto Reparse(const HighlightScopes &hl, const Buffer &buf) -> void;
  auto GetSegments() const -> const std::vector<TextLine> &;
  // What the highlight query captures as one of `names` (a name stands for
  // itself and "<name>.<more>"), in the injected languages too, on lines
  // [line_from, line_to] and clipped to them. Spellcheck reads a file's
  // "comment" this way, and leaves Markdown's code ("text.literal") alone.
  auto CaptureRanges(const Buffer &buf, const std::vector<std::string_view> &names,
                     int line_from, int line_to) const -> std::vector<BufferRange>;
};
