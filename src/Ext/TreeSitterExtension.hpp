#pragma once

#include "Ext/ExtensionAPI.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Ext/Treesitter.hpp"

struct TreeSitterState : ExtensionState {
  TreeSitter ts;

  TreeSitterState(TreeSitter::Language lang);
};

struct TreeSitterExtension : ExtensionAPI {
  TreeSitter::Language lang;

  TreeSitterExtension(TreeSitter::Language lang);

  auto CreateState(DocumentInfo &doc) -> Box<ExtensionState> override;
  void OnBufferOpen(ExtensionState &state, DocumentInfo &doc) override;
  void OnBufferEdit(ExtensionState &state, DocumentInfo &doc, const TextEdit &edit) override;
  auto GetHighlights(ExtensionState &state, DocumentInfo &doc) -> const std::vector<TextLine> & override;
  auto GetCaptureRanges(ExtensionState &state, DocumentInfo &doc, const std::vector<std::string_view> &names,
                        I32 line_from, I32 line_to) -> std::vector<BufferRange> override;
};

// Registers a highlighter for every language in the table (TreeSitter::Languages())
// that has file extensions.
void RegisterTreeSitterExtensions(ExtensionRegistry &registry);
