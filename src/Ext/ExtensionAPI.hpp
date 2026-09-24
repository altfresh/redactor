#pragma once

#include "Ext/HighlightScopes.hpp"
#include "LSP/LspClient.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEdit.hpp"
#include "TextEngine/TextEngine.hpp"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct DocumentInfo {
  Buffer &buffer;
  BufferCurs cursor;
  std::string_view filename;
  std::string_view file_extension;
  const HighlightScopes &hl;
};

// Opaque per-editor state owned by Editor, managed by the extension
struct ExtensionState {
  virtual ~ExtensionState() = default;
};

struct ExtensionAPI {
  virtual ~ExtensionAPI() = default;

  // Lifecycle — extension creates per-editor state
  virtual auto CreateState(DocumentInfo &doc) -> std::unique_ptr<ExtensionState> = 0;

  // Highlighting
  virtual void OnBufferOpen(ExtensionState &/*state*/, DocumentInfo &/*doc*/) {}
  virtual void OnBufferEdit(ExtensionState &/*state*/, DocumentInfo &/*doc*/, const TextEdit &/*edit*/) {}
  virtual void OnBufferSave(ExtensionState &/*state*/, DocumentInfo &/*doc*/) {}
  virtual void OnBufferClose(ExtensionState &/*state*/, DocumentInfo &/*doc*/) {}
  virtual auto GetHighlights(ExtensionState &state, DocumentInfo &doc) -> const std::vector<TextLine> & = 0;

  // Optional capabilities
  virtual auto GetCompletions(ExtensionState &/*state*/, DocumentInfo &/*doc*/) -> std::vector<std::string> { return {}; }
  virtual auto GetDiagnostics(ExtensionState &/*state*/, DocumentInfo &/*doc*/) -> std::vector<LspDiagnostic> { return {}; }
  virtual auto Format(ExtensionState &/*state*/, DocumentInfo &/*doc*/) -> std::vector<LspTextEdit> { return {}; }
  virtual auto ExecuteCommand(ExtensionState &/*state*/, DocumentInfo &/*doc*/, std::string_view /*cmd*/) -> bool { return false; }
};
