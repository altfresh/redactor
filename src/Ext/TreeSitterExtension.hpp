#pragma once

#include "Ext/ExtensionAPI.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/Treesitter.hpp"

struct TreeSitterState : ExtensionState {
  TreeSitter ts;
  TreeSitter *ts_inline = nullptr;
  bool is_markdown = false;

  TreeSitterState(TreeSitter::Language lang, bool markdown);
  ~TreeSitterState() override;
};

struct TreeSitterExtension : ExtensionAPI {
  TreeSitter::Language lang;
  bool markdown;

  TreeSitterExtension(TreeSitter::Language lang, bool markdown = false);

  auto CreateState(DocumentInfo &doc) -> std::unique_ptr<ExtensionState> override;
  void OnBufferOpen(ExtensionState &state, DocumentInfo &doc) override;
  void OnBufferEdit(ExtensionState &state, DocumentInfo &doc, const TextEdit &edit) override;
  auto GetHighlights(ExtensionState &state, DocumentInfo &doc) -> const std::vector<TextLine> & override;
};

// Registers a highlighter for every language in the table (TreeSitter::Languages())
// that has file extensions.
void RegisterTreeSitterExtensions(ExtensionRegistry &registry);

// Minimal fallback for files with no syntax highlighting
struct PlainTextState : ExtensionState {
  std::vector<TextLine> empty_lines;
};

struct PlainTextExtension : ExtensionAPI {
  auto CreateState(DocumentInfo &doc) -> std::unique_ptr<ExtensionState> override;
  auto GetHighlights(ExtensionState &state, DocumentInfo &doc) -> const std::vector<TextLine> & override;
};
