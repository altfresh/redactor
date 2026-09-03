#include "EditorController.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "TextEngine/Editor.hpp"
#include "CrashRecovery.hpp"
#include <filesystem>

void EditorController::SetResources(ResourcePack &res)
{
  this->res = &res;
}

void EditorController::SetExtensionRegistry(ExtensionRegistry &registry)
{
  this->ext_registry = &registry;
}

void EditorController::OpenPath(LspService &lsp, HighlightScopes &hl, std::string_view path)
{
  if (path.empty()) {
    editors.push_back(std::make_unique<Editor>(lsp, hl, *res, *ext_registry));
  } else {
    std::error_code ec;
    std::filesystem::path abs_target = std::filesystem::absolute(path, ec);

    IZ i=0;
    for (auto& editor : editors) {
      if (editor.get()->file_target.is_file) {
        std::filesystem::path abs_existing = std::filesystem::absolute(editor.get()->file_target.filename, ec);
        if (editor.get()->file_target.filename == path || (!abs_target.empty() && abs_existing == abs_target)) {
          this->selected_editor = i;
          editor->Focus();
          return;
        }
      }
      i++;
    }

    auto editor = std::make_unique<Editor>(lsp, hl, *res, *ext_registry, path);
    if (this->crash_recovery) {
      if (auto unsaved = this->crash_recovery->LoadBuffer(std::string(path))) {
        editor = std::make_unique<Editor>(lsp, hl, *res, *ext_registry, path, unsaved->contents);
        editor->cursor_a = {unsaved->cursor_line, unsaved->cursor_col};
        editor->cursor_b = editor->cursor_a;
        editor->is_dirty = true;
        editor->CenterScrollToCursor();
      }
    }
    editor->Focus();
    editors.push_back(std::move(editor));
  }

  this->selected_editor = editors.size() - 1;
}

void EditorController::OpenHome(LspService &lsp, HighlightScopes &hl)
{
  for (size_t i = 0; i < editors.size(); i++) {
    if (editors[i]->is_home) {
      this->selected_editor = i;
      return;
    }
  }
  auto editor = std::make_unique<Editor>(lsp, hl, *res, *ext_registry);
  editor->is_home = true;
  editor->file_target.is_file = false;
  editor->file_target.filename = "Home";
  editors.push_back(std::move(editor));
  this->selected_editor = editors.size() - 1;
}

void EditorController::OpenSettings(LspService &lsp, HighlightScopes &hl)
{
  for (size_t i = 0; i < editors.size(); i++) {
    if (editors[i]->is_settings) {
      this->selected_editor = i;
      return;
    }
  }
  auto editor = std::make_unique<Editor>(lsp, hl, *res, *ext_registry);
  editor->is_settings = true;
  editor->file_target.is_file = false;
  editor->file_target.filename = "Settings";
  editors.push_back(std::move(editor));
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

void EditorController::SaveAs(IZ tab_index, std::string_view filename)
{
  if (tab_index >= 0 && tab_index < editors.size())
  {
    LspService &lsp = editors[tab_index]->lsp_service;
    HighlightScopes &hl = editors[tab_index]->hl;
    Buffer &buf = editors[tab_index]->buffer;

    std::string contents = buf.GetRange(buf.GetWholeRange());

    editors[tab_index].reset(new Editor(lsp, hl, *res, *ext_registry, filename, contents));
    bool saved = editors[tab_index]->Save();
    editors[tab_index]->Focus();
    if (saved && this->crash_recovery) {
      this->crash_recovery->RecordHistory(std::string(filename), contents, "Saved file as");
      this->crash_recovery->ClearBuffer(std::string(filename));
    }
  }
}

auto EditorController::GetEditor() -> Editor*
{
  if (selected_editor >= 0 && selected_editor < editors.size())
    return editors[selected_editor].get();
  return nullptr;
}

Editor* EditorController::GetEditorAt(int index)
{
  if (index >= 0 && index < (int)editors.size())
    return editors[index].get();
  return nullptr;
}

I64 EditorController::GetTabId() const
{
  return selected_editor;
}
