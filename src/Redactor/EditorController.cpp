#include "EditorController.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "TextEngine/Editor.hpp"
#include "CrashRecovery.hpp"
#include "Doctor/Doctor.hpp"
#include "Ext/Extension.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Basics/FS.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <filesystem>

// A file the editor can't show (an image, a PDF...): hand it to the
// system's app for it, rather than doing nothing.
static void _EcOpenExternally(std::string_view path)
{
#ifdef __EMSCRIPTEN__
  Doctor::LogError("Can't open %.*s: not a text file", (int)path.size(), path.data());
#else
  std::error_code ec;
  std::string abs = std::filesystem::absolute(std::filesystem::path(path), ec).lexically_normal().string();
  if (ec) abs = std::string(path);
  Doctor::LogInfo("Not a text file, opening in the system's app: %s", abs.c_str());
  if (!SDL_OpenURL(NormalizePath(abs).c_str())) {
    Doctor::LogError("Failed to open %s externally: %s", abs.c_str(), SDL_GetError());
  }
#endif
}

void EditorController::SetResources(ResourcePack &resources)
{
  this->res = &resources;
}

void EditorController::SetExtensionRegistry(ExtensionRegistry &registry)
{
  this->ext_registry = &registry;
}

void EditorController::OpenPath(LspService &lsp, HighlightScopes &hl, std::string_view path)
{
  if (path.empty()) {
    auto editor = Box<Editor>::Make(lsp, hl, *res, *ext_registry);
    editor->on_document_changed = [](const std::string &p) {
      UmkaHostApi::DispatchDocumentEvent(UmkaHostApi::DocumentEventKind::DID_CHANGE, p);
    };
    editor->on_document_saved = [](const std::string &p) {
      UmkaHostApi::DispatchDocumentEvent(UmkaHostApi::DocumentEventKind::DID_SAVE, p);
    };
    editors.push_back(std::move(editor));
  } else {
    // Already open, maybe under another spelling (a symlink, ".."): two
    // tabs on one file would each save over the other's changes.
    for (auto& editor : editors) {
      if (editor->IsFile(path)) {
        editor->Focus();
        return;
      }
    }

    try {
      auto editor = Box<Editor>::Make(lsp, hl, *res, *ext_registry, path);
      if (this->crash_recovery) {
        if (auto unsaved = this->crash_recovery->LoadBuffer(std::string(path))) {
          editor = Box<Editor>::Make(lsp, hl, *res, *ext_registry, path, unsaved->contents);
          editor->cursor_a = {unsaved->cursor_line, unsaved->cursor_col};
          editor->cursor_b = editor->cursor_a;
          editor->is_dirty = true;
          editor->CenterScrollToCursor();
          if (unsaved->has_disk_record) {
            editor->disk.stamp = unsaved->disk_stamp;
            editor->disk.hash = unsaved->disk_hash;
            // The snapshot doesn't say whether its stamp was racy: an equal
            // stamp proves nothing, so the bytes are compared (see DiskRecord).
            editor->disk.racy = true;
            editor->CheckDisk();
          }
        }
      }
      editor->on_document_changed = [](const std::string &p) {
        UmkaHostApi::DispatchDocumentEvent(UmkaHostApi::DocumentEventKind::DID_CHANGE, p);
      };
      editor->on_document_saved = [](const std::string &p) {
        UmkaHostApi::DispatchDocumentEvent(UmkaHostApi::DocumentEventKind::DID_SAVE, p);
      };
      editor->SetPluginDiagnostics(UmkaHostApi::GetDiagnostics(std::string(path)));
      editor->SetPluginDecorations(UmkaHostApi::GetDecorations(std::string(path)));
      editor->Focus();
      std::string path_str = std::string(path);
      editors.push_back(std::move(editor));
      UmkaHostApi::DispatchDocumentEvent(UmkaHostApi::DocumentEventKind::DID_OPEN, path_str);
    } catch(const BinaryFileError &) {
      _EcOpenExternally(path);
    } catch(const std::exception &e) {
      Doctor::LogError("Failed to open %s: %s", std::string(path).c_str(), e.what());
    }
  }
}

void EditorController::OpenSpecialEditor(LspService &lsp, HighlightScopes &hl, SpecialEditorKind kind, std::string_view arg)
{
  bool is_home = (kind == SpecialEditorKind::HOME);
  bool is_settings = (kind == SpecialEditorKind::SETTINGS);
  bool is_keybindings = (kind == SpecialEditorKind::KEYBINDINGS);
  bool is_roadmap = (kind == SpecialEditorKind::ROADMAP);
  bool is_ext = (kind == SpecialEditorKind::EXTENSION_DETAIL);

  for (auto &ed : editors) {
    if (is_home && ed->is_home) return;
    if (is_settings && ed->is_settings) return;
    if (is_keybindings && ed->is_keybindings) return;
    if (is_roadmap && ed->is_roadmap) return;
    if (is_ext && ed->is_extension_detail && ed->extension_name == arg) {
      ed->Focus();
      return;
    }
  }
  auto editor = Box<Editor>::Make(lsp, hl, *res, *ext_registry);
  if (is_home) {
    editor->is_home = true;
    editor->file_target.filename = "Home";
  } else if (is_settings) {
    editor->is_settings = true;
    editor->file_target.filename = "Settings";
  } else if (is_keybindings) {
    editor->is_keybindings = true;
    editor->file_target.filename = "Keybindings";
  } else if (is_roadmap) {
    editor->is_roadmap = true;
    editor->file_target.filename = "Roadmap";
  } else if (is_ext) {
    editor->is_extension_detail = true;
    editor->extension_name = std::string(arg);
    editor->file_target.filename = "Extension: " + editor->extension_name;
  }
  editor->file_target.is_file = false;
  // Its view draws the tab and this editor only holds it, but it is focused,
  // so keys typed on the page reach it: they mustn't edit (and dirty) it.
  editor->read_only = true;
  editor->Focus();
  editors.push_back(std::move(editor));
}

auto EditorController::IsDirty() const -> bool
{
  for (auto &editor : editors) {
    // A review tab's edits only matter if it is saved; closing it rejects.
    if (editor->is_dirty && !editor->review) {
      return true;
    }
  }
  return false;
}

auto EditorController::IsDirty(IZ tab_index) -> bool
{
  if (tab_index >= 0 && tab_index < (IZ)editors.size())
    return editors[tab_index]->is_dirty && !editors[tab_index]->review;
  return false;
}

void EditorController::CloseTab(IZ tab_index)
{
  if (tab_index >= 0 && tab_index < (IZ)editors.size())
  {
    editors.erase(editors.begin() + tab_index);
  }
}

void EditorController::SaveAs(IZ tab_index, std::string_view filename)
{
  if (tab_index >= 0 && tab_index < (IZ)editors.size())
  {
    LspService &lsp = editors[tab_index]->lsp_service;
    HighlightScopes &hl = editors[tab_index]->hl;
    Buffer &buf = editors[tab_index]->buffer;

    std::string contents = buf.GetRange(buf.GetWholeRange());

    editors[tab_index] = Box<Editor>::Make(lsp, hl, *res, *ext_registry, filename, contents);
    bool saved = editors[tab_index]->Save();
    editors[tab_index]->Focus();
    if (saved && this->crash_recovery) {
      this->crash_recovery->RecordHistory(std::string(filename), contents, "Saved file as");
      this->crash_recovery->ClearBuffer(std::string(filename));
    }
  }
}

Editor* EditorController::GetEditorAt(int index)
{
  if (index >= 0 && index < (int)editors.size())
    return editors[index].get();
  return nullptr;
}

bool EditorController::ApplyWorkspaceEdit(const LspWorkspaceEdit &ws_edit)
{
  bool all_applied = true;
  for (const auto &[path, edits] : ws_edit.changes) {
    if (edits.empty()) continue;

    bool applied_to_open = false;
    for (size_t i = 0; i < this->editors.size(); i++) {
      auto *ed = this->editors[i].get();
      if (ed && ed->IsFile(path)) {
        ed->ApplyTextEdits(edits);
        applied_to_open = true;
        break;
      }
    }

    if (!applied_to_open) {
      auto file_str = FS::ReadRawFileString(path);
      if (!file_str.has_value()) {
        all_applied = false;
        continue;
      }
      Buffer temp_buf;
      temp_buf.Insert({0, 0}, *file_str);
      auto sorted_edits = edits;
      std::sort(sorted_edits.begin(), sorted_edits.end(), [](const LspTextEdit &a, const LspTextEdit &b) {
        if (a.start_line != b.start_line) return a.start_line > b.start_line;
        return a.start_col > b.start_col;
      });
      for (const auto &edit : sorted_edits) {
        BufferCurs from = { (int)edit.start_line, (int)edit.start_col };
        BufferCurs to = { (int)edit.end_line, (int)edit.end_col };
        if (!temp_buf.CursorsEqual(from, to)) {
          temp_buf.Remove({ from, to });
        }
        if (!edit.new_text.empty()) {
          temp_buf.Insert(from, edit.new_text);
        }
      }
      std::string new_content = temp_buf.GetRange(temp_buf.GetWholeRange());
      if (!FS::WriteRawFile(path, {(U8*)new_content.data(), new_content.size()})) {
        all_applied = false;
      }
    }
  }
  return all_applied;
}

void EditorController::LoadTableSettings(Editor &editor)
{
  if (!editor.table_view || !this->crash_recovery) return;
  if (auto json = this->crash_recovery->GetSessionState("table:" + editor.file_target.filename)) {
    editor.table_view->LoadSettingsJson(*json);
  }
}

void EditorController::SaveTableSettings()
{
  for (auto &ed : this->editors) {
    if (!ed->table_view || !ed->table_view->settings_changed) continue;
    ed->table_view->settings_changed = false;
    if (this->crash_recovery) {
      this->crash_recovery->SetSessionState("table:" + ed->file_target.filename, ed->table_view->SettingsJson());
    }
  }
}
