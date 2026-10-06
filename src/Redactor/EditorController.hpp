#pragma once

#include "Basics/Types.hpp"
#include "TextEngine/Editor.hpp"

struct ExtHost;

enum class SpecialEditorKind { HOME, SETTINGS, KEYBINDINGS, EXTENSION_DETAIL };

struct EditorController
{
  std::vector<std::unique_ptr<Editor>> editors;
  ResourcePack *res;
  ExtensionRegistry *ext_registry = nullptr;
  ExtHost *ext_host = nullptr;
  struct CrashRecovery *crash_recovery = nullptr;

  void SetResources(ResourcePack &resources);
  void SetExtensionRegistry(ExtensionRegistry &registry);
  void OpenPath(LspService &lsp, HighlightScopes &hl, std::string_view path="");
  void OpenSpecialEditor(LspService &lsp, HighlightScopes &hl, SpecialEditorKind kind, std::string_view arg="");
  bool IsDirty() const;
  bool IsDirty(IZ tab_index);
  void CloseTab(IZ tab_index);
  void SaveAs(IZ tab_index, std::string_view filename);
  Editor* GetEditorAt(int index);
  // A language server's edit: to the open editor of each file it changes,
  // else to the file on disk. False if a file couldn't be read or written.
  bool ApplyWorkspaceEdit(const LspWorkspaceEdit &ws_edit);
};
