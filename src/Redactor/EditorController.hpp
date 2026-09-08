#pragma once

#include "Basics/Types.hpp"
#include "TextEngine/Editor.hpp"

struct EditorController
{
  std::vector<std::unique_ptr<Editor>> editors;
  ResourcePack *res;
  ExtensionRegistry *ext_registry = nullptr;
  struct CrashRecovery *crash_recovery = nullptr;

  // Temporary: for old Redactor.cpp compatibility during transition
  IZ selected_editor = 0;

  void SetResources(ResourcePack &res);
  void SetExtensionRegistry(ExtensionRegistry &registry);
  void OpenPath(LspService &lsp, HighlightScopes &hl, std::string_view path="");
  void OpenHome(LspService &lsp, HighlightScopes &hl);
  void OpenSettings(LspService &lsp, HighlightScopes &hl);
  bool IsDirty() const;
  bool IsDirty(IZ tab_index);
  void CloseTab(IZ tab_index);
  void SaveAs(IZ tab_index, std::string_view filename);
  Editor* GetEditorAt(int index);

  // Temporary: for old Redactor.cpp compatibility
  auto GetEditor() -> Editor*;
  I64 GetTabId() const;
};
