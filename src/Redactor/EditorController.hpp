#pragma once

#include "Basics/Types.hpp"
#include "TextEngine/Editor.hpp"

struct EditorController
{
  std::vector<std::unique_ptr<Editor>> editors;
  IZ selected_editor;

  void OpenPath(LspService &lsp, HighlightScopes &hl, std::string_view path="");
  bool IsDirty() const; 
  bool IsDirty(IZ tab_index);
  void CloseTab(IZ tab_index);
  auto GetEditor() -> Editor*;
};
