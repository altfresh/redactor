#pragma once

#include "Ext/ExtensionAPI.hpp"
#include <string>
#include <vector>

struct SqliteView;

struct SqlState : ExtensionState {
  std::vector<TextLine> lines;
};

struct SqlExtension : ExtensionAPI {
  SqliteView *sqlite_view = nullptr;

  SqlExtension(SqliteView *view = nullptr);

  auto CreateState(DocumentInfo &doc) -> std::unique_ptr<ExtensionState> override;
  void OnBufferOpen(ExtensionState &state, DocumentInfo &doc) override;
  void OnBufferEdit(ExtensionState &state, DocumentInfo &doc, const TextEdit &edit) override;
  auto GetHighlights(ExtensionState &state, DocumentInfo &doc) -> const std::vector<TextLine> & override;
  auto GetCompletions(ExtensionState &state, DocumentInfo &doc) -> std::vector<std::string> override;

  void Reparse(SqlState &state, DocumentInfo &doc);
};
