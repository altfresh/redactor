#pragma once

#include "Ext/ExtensionAPI.hpp"

struct UmkaState : ExtensionState {
  std::vector<TextLine> lines;
  bool dirty = true;
};

struct UmkaExtension : ExtensionAPI {
  auto CreateState(DocumentInfo &doc) -> std::unique_ptr<ExtensionState> override;
  void OnBufferOpen(ExtensionState &state, DocumentInfo &doc) override;
  void OnBufferEdit(ExtensionState &state, DocumentInfo &doc, const TextEdit &edit) override;
  auto GetHighlights(ExtensionState &state, DocumentInfo &doc) -> const std::vector<TextLine> & override;
  auto GetCompletions(ExtensionState &state, DocumentInfo &doc) -> std::vector<std::string> override;
};
