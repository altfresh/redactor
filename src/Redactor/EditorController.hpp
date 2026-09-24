#pragma once

#include "Basics/Types.hpp"
#include "TextEngine/Editor.hpp"

enum class SpecialEditorKind { HOME, SETTINGS, KEYBINDINGS };

struct EditorController
{
  std::vector<std::unique_ptr<Editor>> editors;
  ResourcePack *res;
  ExtensionRegistry *ext_registry = nullptr;
  struct CrashRecovery *crash_recovery = nullptr;

  void SetResources(ResourcePack &resources);
  void SetExtensionRegistry(ExtensionRegistry &registry);
  void OpenPath(LspService &lsp, HighlightScopes &hl, std::string_view path="");
  void OpenSpecialEditor(LspService &lsp, HighlightScopes &hl, SpecialEditorKind kind);
  bool IsDirty() const;
  bool IsDirty(IZ tab_index);
  void CloseTab(IZ tab_index);
  void SaveAs(IZ tab_index, std::string_view filename);
  Editor* GetEditorAt(int index);
};
