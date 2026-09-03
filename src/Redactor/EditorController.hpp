#pragma once

#include "Basics/Types.hpp"
#include "TextEngine/Editor.hpp"

struct EditorController
{
  std::vector<std::unique_ptr<Editor>> editors;
  IZ selected_editor;
  ResourcePack *res;
  ExtensionRegistry *ext_registry = nullptr;
  struct CrashRecovery *crash_recovery = nullptr;

  void SetResources(ResourcePack &res);
  void SetExtensionRegistry(ExtensionRegistry &registry);
  void OpenPath(LspService &lsp, HighlightScopes &hl, std::string_view path="");
  void OpenHome(LspService &lsp, HighlightScopes &hl);
  void OpenSettings(LspService &lsp, HighlightScopes &hl);
  bool IsDirty() const;
  bool IsDirty(IZ tab_index);
  void CloseTab(IZ tab_index);
  void SaveAs(IZ tab_index, std::string_view filename);
  auto GetEditor() -> Editor*;
  Editor* GetEditorAt(int index);
  I64 GetTabId() const;
};
