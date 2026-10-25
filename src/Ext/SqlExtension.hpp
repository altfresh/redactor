#pragma once

#include "Ext/ExtensionAPI.hpp"
#include <string>
#include <vector>

struct ISqlSchemaProvider {
  virtual ~ISqlSchemaProvider() = default;
  virtual bool IsConnected() const = 0;
  virtual std::vector<std::string> GetTableNames() const = 0;
  virtual std::vector<std::string> GetAllColumnNames() const = 0;
};

struct SqlState : ExtensionState {
  std::vector<TextLine> lines;
};

struct SqlExtension : ExtensionAPI {
  ISqlSchemaProvider *schema_provider = nullptr;

  SqlExtension(ISqlSchemaProvider *provider = nullptr);

  auto CreateState(DocumentInfo &doc) -> Box<ExtensionState> override;
  void OnBufferOpen(ExtensionState &state, DocumentInfo &doc) override;
  void OnBufferEdit(ExtensionState &state, DocumentInfo &doc, const TextEdit &edit) override;
  auto GetHighlights(ExtensionState &state, DocumentInfo &doc) -> const std::vector<TextLine> & override;
  auto GetCompletions(ExtensionState &state, DocumentInfo &doc) -> std::vector<std::string> override;

  void Reparse(SqlState &state, DocumentInfo &doc);
};
