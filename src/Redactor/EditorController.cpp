#include "EditorController.hpp"
#include "Ext/HighlightScopes.hpp"
#include "TextEngine/Editor.hpp"

void EditorController::OpenPath(LspService &lsp, HighlightScopes &hl, std::string_view path)
{
  if (path.empty()) {
    editors.push_back(std::make_unique<Editor>(lsp, hl));
  } else {
    IZ i=0;
    for (auto& editor : editors) {
      if (editor.get()->file_target.is_file && editor.get()->file_target.filename == path) {
        this->selected_editor = i;
        editor->Focus();
        return;
      }
      i++;
    }

    auto editor = std::make_unique<Editor>(lsp, hl, path);
    editor->Focus();
    editors.push_back(std::move(editor));
  }

  this->selected_editor = editors.size() - 1;
}

auto EditorController::IsDirty() const -> bool
{
  for (auto &editor : editors) {
    if (editor->is_dirty) {
      return true;
    }
  }
  return false;
}

auto EditorController::IsDirty(IZ tab_index) -> bool
{
  if (tab_index >= 0 && tab_index < editors.size())
    return editors[tab_index]->is_dirty;
  return false;
}

void EditorController::CloseTab(IZ tab_index)
{
  if (tab_index >= 0 && tab_index < editors.size())
  {
    editors.erase(editors.begin() + tab_index);
    if (selected_editor >= editors.size()) {
      selected_editor = editors.size() - 1;
    }
    if (selected_editor < 0) {
      selected_editor = 0;
    }
  }
}

auto EditorController::GetEditor() -> Editor*
{
  if (selected_editor >= 0 && selected_editor < editors.size())
    return editors[selected_editor].get();
  return nullptr;
}
