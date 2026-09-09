#include "Basics/Box.hpp"
#include "Redactor.hpp"
#include "Ext/TreeSitterExtension.hpp"
#include "Ext/UmkaExtension.hpp"
#include "Ext/SqlExtension.hpp"
#include "Redactor/RegisterBuiltinCommands.hpp"
#include "Basics/TempStringBuf.hpp"
#include "Redactor/ActionMenu.hpp"
#include "Redactor/ContextMenu.hpp"
#include "Redactor/Popup.hpp"
#include "Redactor_Views.hpp"
#include "Redactor/StatusBar.hpp"
#include "Redactor/TabView.hpp"
#include "SDL3/SDL_dialog.h"
#include "SDL3/SDL_init.h"
#include "Doctor/Doctor.hpp"
#include "Basics/FS.hpp"
#include "UI/Builder.hpp"
#include "UI/Layout.hpp"
#include "Button.hpp"
#include "TextEngine/Minimap.hpp"
#include "TextEngine/Diff.hpp"
#include "TextEngine/DiffVis.hpp"
#include <string_view>
#include <algorithm>

struct SaveFileContext
{
  I64 tab_id;
  CmdBuf &cmd_buf;
};

static void OpenFile(Redactor &redactor, std::string_view file)
{
  redactor.open_file_que.Send({(U8*)file.data(), file.size()});
}

static void OpenFileCallback(void *userdata, const char *const *filelist, int filter)
{
  Redactor *redactor = (Redactor*)userdata;
  if (!filelist) {
    const char *err = SDL_GetError();
    Doctor::LogWarning("SDL file dialog failed/unavailable: %s. Opening built-in picker fallback.", (err && err[0]) ? err : "None");
    if (redactor) {
      redactor->OpenFilePicker(redactor->pending_dialog_mode);
    }
    return;
  }

  for (UZ i = 0; filelist[i]; i++) {
    OpenFile(*redactor, filelist[i]);
  }
}

static void SaveFileCallback(void *userdata, const char *const *filelist, int filter)
{
  SaveFileContext *ctx = (SaveFileContext*)userdata;
  if (!ctx) return;

  if (!filelist || !filelist[0]) {
    delete ctx;
    return;
  }

  const char *fname = filelist[0];
  ctx->cmd_buf.PutCmd("editor:save");
  ctx->cmd_buf.PutInt(ctx->tab_id);
  ctx->cmd_buf.PutStr(fname);
  delete ctx;
}

static void OpenEmptyFile(Redactor &redactor)
{
  redactor.open_file_que.Send({});
}

void Redactor::OpenFileDialog()
{
  this->pending_dialog_mode = FilePickerMode::OPEN_FILE;
#ifdef REDACTOR_WEB
  this->OpenFilePicker(FilePickerMode::OPEN_FILE);
#else
  SDL_ShowOpenFileDialog(OpenFileCallback, this, this->sdl_window, NULL, 0, NULL, true);
#endif
}

static void SaveFileDialog(Redactor &redactor)
{
#ifndef REDACTOR_WEB
  auto ctx = new SaveFileContext{redactor.editor_controller.GetTabId(), redactor.cmd_buf};
  SDL_ShowSaveFileDialog(SaveFileCallback, ctx, redactor.sdl_window, NULL, 0, NULL);
#endif
}

static void SaveFile(Redactor &redactor)
{
  if (redactor.GetEditor()) {
    if (!redactor.GetEditor()->Save()) {
      SaveFileDialog(redactor);
    } else {
      std::string fname = redactor.GetEditor()->file_target.filename;
      std::string content = redactor.GetEditor()->buffer.GetRange(redactor.GetEditor()->buffer.GetWholeRange());
      redactor.crash_recovery.RecordHistory(fname, content, "Saved file");
      redactor.crash_recovery.ClearBuffer(fname);
      redactor.llm_service.retriever.IndexFile(fname, content);
    }
  }
}

static void OpenFolderDialog(Redactor &redactor)
{
  redactor.pending_dialog_mode = FilePickerMode::OPEN_FOLDER;
#ifdef REDACTOR_WEB
  redactor.OpenFilePicker(FilePickerMode::OPEN_FOLDER);
#else
  SDL_ShowOpenFolderDialog(OpenFileCallback, &redactor, redactor.sdl_window, NULL, false);
#endif
}

static void CloseTab(Redactor &redactor, IZ i)
{
  if (redactor.editor_controller.IsDirty(i)) {
    redactor.unsaved.changes = true;
    redactor.unsaved.file_index = i;
  } else {
    redactor.editor_controller.CloseTab(i);
  }
}

static bool CaseInsensitiveFind(std::string_view haystack, std::string_view needle, size_t &found_pos, size_t start_pos = 0)
{
  if (needle.empty()) return false;
  if (start_pos >= haystack.size()) return false;
  
  auto it = std::search(
    haystack.begin() + start_pos, haystack.end(),
    needle.begin(), needle.end(),
    [](char ch1, char ch2) {
      return std::tolower((unsigned char)ch1) == std::tolower((unsigned char)ch2);
    }
  );
  
  if (it != haystack.end()) {
    found_pos = std::distance(haystack.begin(), it);
    return true;
  }
  return false;
}

void Redactor::UpdateSearchMatches()
{
  this->search.matches.clear();
  this->search.match_index = 0;

  auto *editor = this->GetEditor();
  if (!editor || this->search.buf.buf.empty()) return;

  std::string_view query = this->search.buf.buf;
  if (query.empty()) return;

  for (IZ l = 0; l < (IZ)editor->buffer.lines.size(); l++) {
    std::string_view line_text(editor->buffer.lines[l].data);
    size_t pos = 0;
    if (this->search.match_case) {
      while ((pos = line_text.find(query, pos)) != std::string_view::npos) {
        BufferCurs from = { (int)l, (int)pos };
        BufferCurs to = { (int)l, (int)(pos + query.length()) };
        this->search.matches.push_back({ from, to });
        pos += query.length();
      }
    } else {
      size_t found_pos = 0;
      while (CaseInsensitiveFind(line_text, query, found_pos, pos)) {
        BufferCurs from = { (int)l, (int)found_pos };
        BufferCurs to = { (int)l, (int)(found_pos + query.length()) };
        this->search.matches.push_back({ from, to });
        pos = found_pos + query.length();
      }
    }
  }

  if (!this->search.matches.empty()) {
    editor->cursor_b = this->search.matches[0].from;
    editor->cursor_a = this->search.matches[0].to;
    editor->CenterScrollToCursor();
  }
}

void Redactor::SearchNextMatch()
{
  if (this->search.matches.empty()) return;
  this->search.match_index = (this->search.match_index + 1) % this->search.matches.size();
  auto *editor = this->GetEditor();
  if (editor) {
    auto m = this->search.matches[this->search.match_index];
    editor->cursor_b = m.from;
    editor->cursor_a = m.to;
    editor->CenterScrollToCursor();
  }
}

void Redactor::SearchPrevMatch()
{
  if (this->search.matches.empty()) return;
  if (this->search.match_index == 0) {
    this->search.match_index = this->search.matches.size() - 1;
  } else {
    this->search.match_index--;
  }
  auto *editor = this->GetEditor();
  if (editor) {
    auto m = this->search.matches[this->search.match_index];
    editor->cursor_b = m.from;
    editor->cursor_a = m.to;
    editor->CenterScrollToCursor();
  }
}

void Redactor::ReplaceCurrentMatch()
{
  auto *editor = this->GetEditor();
  if (!editor || this->search.matches.empty() || this->search.match_index >= (IZ)this->search.matches.size()) return;

  auto m = this->search.matches[this->search.match_index];
  editor->cursor_b = m.from;
  editor->cursor_a = m.to;
  editor->action_log.NewBatch();
  editor->Insert(this->search.replace_buf.buf);
  this->UpdateSearchMatches();
}

void Redactor::ReplaceAllMatches()
{
  auto *editor = this->GetEditor();
  if (!editor || this->search.matches.empty()) return;

  std::string replacement = this->search.replace_buf.buf;
  editor->action_log.NewBatch();
  for (int i = (int)this->search.matches.size() - 1; i >= 0; --i) {
    auto m = this->search.matches[i];
    editor->cursor_b = m.from;
    editor->cursor_a = m.to;
    editor->Insert(replacement);
  }
  this->UpdateSearchMatches();
}

static void UpdateSearchMatches(Redactor &redactor) { redactor.UpdateSearchMatches(); }
static void SearchNextMatch(Redactor &redactor) { redactor.SearchNextMatch(); }
static void SearchPrevMatch(Redactor &redactor) { redactor.SearchPrevMatch(); }
static void ReplaceCurrentMatch(Redactor &redactor) { redactor.ReplaceCurrentMatch(); }
static void ReplaceAllMatches(Redactor &redactor) { redactor.ReplaceAllMatches(); }

static void TryOpenFile(Redactor &redactor, std::string_view path)
{
  try {
    if (path == "") {
      redactor.editor_controller.OpenPath(*redactor.lsp_service, redactor.hl);
    } else {
      redactor.editor_controller.OpenPath(*redactor.lsp_service, redactor.hl, path);
    }

  } catch (const std::exception &e) {
    redactor.error_view.Error("Error opening a file", e.what());
  }
}

static bool IsDbFile(std::string_view path)
{
  std::string ext = std::filesystem::path(path).extension().string();
  return (ext == ".db" || ext == ".sqlite" || ext == ".sqlite3");
}

static void FlushOpenFileQueue(Redactor &redactor)
{
  MsgQue::Packet packet;
  while (redactor.open_file_que.Peek(packet)) {
    std::string path{(char*)packet.data(), packet.size()};

    if (path.empty()) {
      TryOpenFile(redactor, path);
    } else {
      try {
        if (FS::IsDir(path)) {
          redactor.file_tree = FileTree(path);
          redactor.crash_recovery.Init(std::string(path));
          redactor.editor_controller.crash_recovery = &redactor.crash_recovery;
          redactor.layout.show_sidebar = true;
          redactor.sidebar_view = SidebarViewKind::FILE_TREE;
          redactor.IndexWorkspaceForAi(path);
        } else if (IsDbFile(path)) {
          redactor.sqlite_view.db_path = path;
          redactor.sqlite_view.Connect(path);
          redactor.layout.show_sidebar = true;
          redactor.sidebar_view = SidebarViewKind::SQLITE;
        } else {
          TryOpenFile(redactor, path);
        }
      } catch (const std::exception &e) {
        redactor.error_view.Error("Error opening path", e.what());
      }
    }
  }
}

ClaudeSelectionInfo GetClaudeSelectionInfo(Redactor &redactor) {
  ClaudeSelectionInfo info;
  auto *editor = redactor.GetEditor();
  if (editor && editor->file_target.is_file && !editor->is_home && !editor->is_settings) {
    info.has_file = true;
    info.file = editor->file_target.filename;

    auto curs_less = [](const BufferCurs &a, const BufferCurs &b) {
      if (a.line != b.line) return a.line < b.line;
      return a.column < b.column;
    };
    auto curs_equal = [](const BufferCurs &a, const BufferCurs &b) {
      return a.line == b.line && a.column == b.column;
    };

    BufferCurs start = curs_less(editor->cursor_a, editor->cursor_b) ? editor->cursor_a : editor->cursor_b;
    BufferCurs end = curs_less(editor->cursor_a, editor->cursor_b) ? editor->cursor_b : editor->cursor_a;

    info.start_line = start.line + 1;
    info.start_col = start.column;
    info.end_line = end.line + 1;
    info.end_col = end.column;
    info.text = curs_equal(start, end) ? "" : editor->buffer.GetRange({start, end});
  }
  return info;
}

static void SetupClaudeBridge(Redactor &redactor) {
  redactor.claude_bridge.delegates.getCurrentSelection = [&redactor]() -> std::string {
    ClaudeSelectionInfo info = GetClaudeSelectionInfo(redactor);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "file", info.file.c_str());
    if (info.has_file) {
      cJSON *sel = cJSON_CreateObject();
      cJSON *start_obj = cJSON_CreateObject();
      cJSON_AddNumberToObject(start_obj, "line", info.start_line);
      cJSON_AddNumberToObject(start_obj, "column", info.start_col);
      cJSON_AddItemToObject(sel, "start", start_obj);

      cJSON *end_obj = cJSON_CreateObject();
      cJSON_AddNumberToObject(end_obj, "line", info.end_line);
      cJSON_AddNumberToObject(end_obj, "column", info.end_col);
      cJSON_AddItemToObject(sel, "end", end_obj);

      cJSON_AddItemToObject(root, "selection", sel);
      cJSON_AddStringToObject(root, "selectedText", info.text.c_str());
    } else {
      cJSON_AddNullToObject(root, "selection");
      cJSON_AddStringToObject(root, "selectedText", "");
    }

    Box<char> str(cJSON_PrintUnformatted(root));
    std::string result = str ? str.get() : "{}";
    
    cJSON_Delete(root);
    return result;
  };

  redactor.claude_bridge.delegates.getOpenEditors = [&redactor]() -> std::string {
    cJSON *root = cJSON_CreateObject();
    cJSON *editors_arr = cJSON_CreateArray();

    const auto &editors = redactor.editor_controller.editors;
    for (size_t i = 0; i < editors.size(); i++) {
      const auto &ed = editors[i];
      cJSON *item = cJSON_CreateObject();
      std::string fname = ed->file_target.filename;
      if (fname.empty()) {
        if (ed->is_home) fname = "Home";
        else if (ed->is_settings) fname = "Settings";
        else fname = "Untitled";
      }
      cJSON_AddStringToObject(item, "file", fname.c_str());
      cJSON_AddBoolToObject(item, "isDirty", ed->is_dirty);
      cJSON_AddBoolToObject(item, "isActive", (i == (size_t)redactor.editor_controller.selected_editor));
      cJSON_AddItemToArray(editors_arr, item);
    }

    cJSON_AddItemToObject(root, "editors", editors_arr);
    Box<char> str(cJSON_PrintUnformatted(root));
    std::string result = str ? str.get() : "{}";
    
    cJSON_Delete(root);
    return result;
  };

  redactor.claude_bridge.delegates.getWorkspaceFolders = [&redactor]() -> std::string {
    cJSON *root = cJSON_CreateObject();
    cJSON *folders_arr = cJSON_CreateArray();

    std::string ws = redactor.claude_bridge.workspace_dir;
    if (ws.empty() && redactor.file_tree.has_value() && redactor.file_tree->GetRoot()) {
      ws = redactor.file_tree->GetRoot()->path.string();
    }
    if (ws.empty()) ws = ".";

    cJSON_AddItemToArray(folders_arr, cJSON_CreateString(ws.c_str()));
    cJSON_AddItemToObject(root, "workspaceFolders", folders_arr);

    Box<char> str(cJSON_PrintUnformatted(root));
    std::string result = str ? str.get() : "{}";
    
    cJSON_Delete(root);
    return result;
  };

  redactor.claude_bridge.delegates.getDiagnostics = [&redactor](const std::string &uri_filter) -> std::string {
    cJSON *root = cJSON_CreateObject();
    cJSON *diag_arr = cJSON_CreateArray();

    if (redactor.lsp_service) {
      for (const auto &pair : redactor.lsp_service->_clients) {
        if (!uri_filter.empty() && pair.first.find(uri_filter) == std::string::npos) {
          continue;
        }
        for (const auto &d : pair.second->diagnostics) {
          cJSON *diag = cJSON_CreateObject();
          cJSON_AddStringToObject(diag, "file", pair.first.c_str());
          cJSON_AddNumberToObject(diag, "line", d.line_start + 1);
          cJSON_AddStringToObject(diag, "message", d.msg.c_str());
          cJSON_AddStringToObject(diag, "severity", "error");
          cJSON_AddItemToArray(diag_arr, diag);
        }
      }
    }

    cJSON_AddItemToObject(root, "diagnostics", diag_arr);
    Box<char> str(cJSON_PrintUnformatted(root));
    std::string result = str ? str.get() : "{}";
    
    cJSON_Delete(root);
    return result;
  };

  redactor.claude_bridge.delegates.openFile = [&redactor](const std::string &path, int line, int col) -> std::string {
    cJSON *root = cJSON_CreateObject();
    if (path.empty()) {
      cJSON_AddBoolToObject(root, "success", false);
      cJSON_AddStringToObject(root, "error", "File path cannot be empty");
    } else {
      redactor.open_file_que.Send({(U8*)path.data(), path.size()});
      if (line > 0) {
        redactor.search_view.pending_nav = true;
        redactor.search_view.pending_line = line - 1;
        redactor.search_view.pending_column = col;
        redactor.search_view.pending_query = "";
      }
      cJSON_AddBoolToObject(root, "success", true);
      cJSON_AddStringToObject(root, "path", path.c_str());
    }

    Box<char> str(cJSON_PrintUnformatted(root));
    std::string result = str ? str.get() : "{}";
    
    cJSON_Delete(root);
    return result;
  };

  redactor.claude_bridge.delegates.openDiff = [&redactor](const std::string &path, const std::string &new_content) -> std::string {
    cJSON *root = cJSON_CreateObject();
    if (path.empty()) {
      cJSON_AddBoolToObject(root, "success", false);
      cJSON_AddStringToObject(root, "error", "File path cannot be empty");
    } else {
      auto disk_content = FS::ReadRawFileString(path);
      std::string old_str = disk_content.has_value() ? *disk_content : "";
      std::string diff_str = DiffComputeUnified(old_str, new_content, path + " (disk)", path + " (claude)");

      if (diff_str.empty()) {
        cJSON_AddBoolToObject(root, "success", true);
        cJSON_AddStringToObject(root, "message", "No differences between disk and newContent");
      } else {
        try {
          auto diff = DiffParse(diff_str);
          auto [buf, ds] = DiffVisualize(diff);
          auto diff_editor = std::make_unique<Editor>(*redactor.lsp_service, redactor.hl, redactor.res.pack, redactor.ext_registry);
          diff_editor->is_diff = true;
          diff_editor->buffer = std::move(buf);
          diff_editor->diff_segments = ds;
          diff_editor->file_target.is_file = true;
          diff_editor->file_target.filename = path + ".diff";
          diff_editor->is_dirty = false;
          diff_editor->Focus();

          redactor.editor_controller.editors.push_back(std::move(diff_editor));
          redactor.editor_controller.selected_editor = redactor.editor_controller.editors.size() - 1;

          cJSON_AddBoolToObject(root, "success", true);
          cJSON_AddStringToObject(root, "path", path.c_str());
        } catch (const std::exception &e) {
          cJSON_AddBoolToObject(root, "success", false);
          cJSON_AddStringToObject(root, "error", e.what());
        }
      }
    }

    Box<char> str(cJSON_PrintUnformatted(root));
    std::string result = str ? str.get() : "{}";
    
    cJSON_Delete(root);
    return result;
  };

  redactor.claude_bridge.delegates.saveDocument = [&redactor](const std::string &path) -> std::string {
    cJSON *root = cJSON_CreateObject();
    if (path.empty()) {
      cJSON_AddBoolToObject(root, "success", false);
      cJSON_AddStringToObject(root, "error", "File path cannot be empty");
    } else {
      bool saved = false;
      for (auto &ed : redactor.editor_controller.editors) {
        if (ed->file_target.filename == path) {
          saved = ed->Save();
          break;
        }
      }
      cJSON_AddBoolToObject(root, "success", saved);
      cJSON_AddStringToObject(root, "path", path.c_str());
    }

    Box<char> str(cJSON_PrintUnformatted(root));
    std::string result = str ? str.get() : "{}";
    
    cJSON_Delete(root);
    return result;
  };

  redactor.claude_bridge.delegates.closeAllDiffTabs = [&redactor]() -> std::string {
    int closed_count = 0;
    auto &editors = redactor.editor_controller.editors;
    for (IZ i = (IZ)editors.size() - 1; i >= 0; i--) {
      if (editors[i]->is_diff) {
        redactor.editor_controller.CloseTab(i);
        closed_count++;
      }
    }

    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "success", true);
    cJSON_AddNumberToObject(root, "closedCount", closed_count);

    Box<char> str(cJSON_PrintUnformatted(root));
    std::string result = str ? str.get() : "{}";
    
    cJSON_Delete(root);
    return result;
  };

  redactor.claude_bridge.delegates.findReferences = [&redactor](const std::string &path, int line, int col) -> std::string {
    cJSON *root = cJSON_CreateObject();
    cJSON *refs_arr = cJSON_CreateArray();

    if (redactor.lsp_service) {
      if (auto *client = redactor.lsp_service->GetClient(path)) {
        client->SendReqReferences({
          .text_document_uri = path,
          .cursor_line = line,
          .cursor_column = col,
          .include_declaration = true
        });
      }
    }

    cJSON_AddItemToObject(root, "references", refs_arr);
    cJSON_AddBoolToObject(root, "success", true);
    Box<char> str(cJSON_PrintUnformatted(root));
    std::string result = str ? str.get() : "{}";
    
    cJSON_Delete(root);
    return result;
  };

  redactor.claude_bridge.delegates.getCodeActions = [&redactor](const std::string &path, int start_l, int start_c, int end_l, int end_c) -> std::string {
    cJSON *root = cJSON_CreateObject();
    cJSON *actions_arr = cJSON_CreateArray();

    if (redactor.lsp_service) {
      if (auto *client = redactor.lsp_service->GetClient(path)) {
        client->SendReqCodeAction({
          .text_document_uri = path,
          .start_line = start_l,
          .start_column = start_c,
          .end_line = end_l,
          .end_column = end_c
        });
      }
    }

    cJSON_AddItemToObject(root, "codeActions", actions_arr);
    cJSON_AddBoolToObject(root, "success", true);
    Box<char> str(cJSON_PrintUnformatted(root));
    std::string result = str ? str.get() : "{}";
    
    cJSON_Delete(root);
    return result;
  };

  redactor.claude_bridge.delegates.formatDocument = [&redactor](const std::string &path) -> std::string {
    bool requested = false;
    if (redactor.lsp_service) {
      if (auto *client = redactor.lsp_service->GetClient(path)) {
        client->SendReqFormatting({
          .text_document_uri = path,
          .tab_size = 2,
          .insert_spaces = true
        });
        requested = true;
      }
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "success", requested);
    Box<char> str(cJSON_PrintUnformatted(root));
    std::string result = str ? str.get() : "{}";
    
    cJSON_Delete(root);
    return result;
  };

  redactor.claude_bridge.delegates.renameSymbol = [&redactor](const std::string &path, int line, int col, const std::string &new_name) -> std::string {
    bool requested = false;
    if (redactor.lsp_service) {
      if (auto *client = redactor.lsp_service->GetClient(path)) {
        client->SendReqRename({
          .text_document_uri = path,
          .cursor_line = line,
          .cursor_column = col,
          .new_name = new_name
        });
        requested = true;
      }
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "success", requested);
    Box<char> str(cJSON_PrintUnformatted(root));
    std::string result = str ? str.get() : "{}";
    
    cJSON_Delete(root);
    return result;
  };

  redactor.claude_bridge.delegates.getSignatureHelp = [&redactor](const std::string &path, int line, int col) -> std::string {
    if (redactor.lsp_service) {
      if (auto *client = redactor.lsp_service->GetClient(path)) {
        client->SendReqSignatureHelp({
          .text_document_uri = path,
          .cursor_line = line,
          .cursor_column = col,
          .trigger_char = "",
          .is_retrigger = false
        });
        if (client->signature_help.has_value() && client->signature_help->available) {
          cJSON *root = cJSON_CreateObject();
          cJSON_AddNumberToObject(root, "activeSignature", client->signature_help->active_signature);
          cJSON_AddNumberToObject(root, "activeParameter", client->signature_help->active_parameter);
          cJSON *sigs_arr = cJSON_CreateArray();
          for (const auto &s : client->signature_help->signatures) {
            cJSON *s_obj = cJSON_CreateObject();
            cJSON_AddStringToObject(s_obj, "label", s.label.c_str());
            if (!s.documentation.empty()) cJSON_AddStringToObject(s_obj, "documentation", s.documentation.c_str());
            cJSON *params_arr = cJSON_CreateArray();
            for (const auto &p : s.parameters) {
              cJSON *p_obj = cJSON_CreateObject();
              cJSON_AddStringToObject(p_obj, "label", p.label.c_str());
              if (!p.documentation.empty()) cJSON_AddStringToObject(p_obj, "documentation", p.documentation.c_str());
              cJSON_AddItemToArray(params_arr, p_obj);
            }
            cJSON_AddItemToObject(s_obj, "parameters", params_arr);
            cJSON_AddItemToArray(sigs_arr, s_obj);
          }
          cJSON_AddItemToObject(root, "signatures", sigs_arr);
          Box<char> str(cJSON_PrintUnformatted(root));
          std::string result = str ? str.get() : "{}";
          
          cJSON_Delete(root);
          return result;
        }
      }
    }
    return "{\"signatures\":[]}";
  };
}

static SDL_HitTestResult WithinHittableArea(const SDL_Point *area, int width, int height, int border_size)
{
  int dir_x = 0;
  int dir_y = 0;

  if (area->x < border_size) {
    dir_x = -1;
  } else if (area->x > width - border_size) {
    dir_x = 1;
  }

  if (area->y < border_size) {
    dir_y = -1;
  } else if (area->y > height - border_size) {
    dir_y = 1;
  }

  if (dir_x == -1 && dir_y ==  0) return SDL_HITTEST_RESIZE_LEFT;
  if (dir_x ==  1 && dir_y ==  0) return SDL_HITTEST_RESIZE_RIGHT;
  if (dir_x ==  0 && dir_y == -1) return SDL_HITTEST_RESIZE_TOP;
  if (dir_x ==  0 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOM;
  if (dir_x == -1 && dir_y == -1) return SDL_HITTEST_RESIZE_TOPLEFT;
  if (dir_x ==  1 && dir_y == -1) return SDL_HITTEST_RESIZE_TOPRIGHT;
  if (dir_x ==  1 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
  if (dir_x == -1 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOMLEFT;

  return SDL_HITTEST_NORMAL;
}

static SDL_HitTestResult HitTest(SDL_Window *win, const SDL_Point *area, void *data)
{
  Redactor *redactor = (Redactor*)data;

  SDL_HitTestResult result = SDL_HITTEST_NORMAL;

  if (redactor->focus.GetImmediateHoverHash({(F32)area->x, (F32)area->y}) == redactor->titlebar_hash) {
    result = SDL_HITTEST_DRAGGABLE;
  }

  int window_w, window_h;
  SDL_GetWindowSize(win, &window_w, &window_h);

  if (!(SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED)) {
    SDL_HitTestResult _result = WithinHittableArea(area, window_w, window_h, 10);
    // Only apply resize zones when not over an interactive element (e.g. toolbar buttons)
    U64 hover_hash = redactor->focus.GetImmediateHoverHash({(F32)area->x, (F32)area->y});
    bool over_button = hover_hash != 0 && hover_hash != redactor->titlebar_hash;
    if (_result != SDL_HITTEST_NORMAL && !over_button) {
      result = _result;
    }
  }

  return result;
}

static void AssertSDL(bool test, const char *message)
{
  if (!test) {
    SDL_Log("%s: %s", message, SDL_GetError());
    exit(1);
  }
}

static void AddCommandFromLayoutResult(GfxBuilder *gfx, LayoutResultObj *obj)
{
  Rect rect = obj->rect;

  if (obj->clipped) {
    gfx->BeginClip(obj->clip_rect);
  }

  switch (obj->element->media_type) {
  case UiMediaType::NONE:
    if (obj->element->color != 0) {
      gfx->AddRect(obj->element->color, obj->rect);
    }
    if (rect.w > 0 && rect.h > 0) {
      bool has_top = obj->element->color_top != 0;
      bool has_bottom = obj->element->color_bottom != 0;
      bool has_left = obj->element->color_left != 0;
      bool has_right = obj->element->color_right != 0;

      if (has_top)
        gfx->AddRect(obj->element->color_top, {rect.x, rect.y, rect.w, 1});
      if (has_bottom)
        gfx->AddRect(obj->element->color_bottom, {rect.x, rect.y + rect.h - 1, rect.w, 1});
      
      F32 left_y = rect.y + (has_top ? 1 : 0);
      F32 left_h = rect.h - (has_top ? 1 : 0) - (has_bottom ? 1 : 0);
      
      if (left_h > 0) {
        if (has_left)
          gfx->AddRect(obj->element->color_left, {rect.x, left_y, 1, left_h});
        if (has_right)
          gfx->AddRect(obj->element->color_right, {rect.x + rect.w - 1, left_y, 1, left_h});
      }
    }
    break;
  case UiMediaType::IMAGE:
    gfx->AddImage(obj->element->resource, obj->rect, obj->element->color);
    break;
  case UiMediaType::TEXT:
    gfx->AddText(obj->element->resource, obj->element->text, obj->element->color, obj->rect);
    break;
  }

  if (obj->clipped) {
    gfx->EndClip();
  }
}

static bool PutIconButton(UiBuilder &ui, ConstCStr res_id, F32 size, ConstCStr id, bool selected=false)
{
  bool pressed = false;

  ui.BeginRow();
    ui.SetID(id);
    if (ui.IsHovered() || selected) {
      ui.SetColor(0x444444FF);
    }
    ui.SetPointerCursor();
    pressed = ui.IsClicked();
    ui.SetPadding(10, 10);
    ui.MediaImage(res_id, size, 0xCCCCCCFF);
  ui.End();

  return pressed;
}

#include "FileIcons.hpp"


void MaximizeOrRestore(SDL_Window *window)
{
  if (SDL_GetWindowFlags(window)&SDL_WINDOW_MAXIMIZED) {
    SDL_RestoreWindow(window);
  } else {
    SDL_MaximizeWindow(window);
  }
}

static bool PutTextBtn(UiBuilder &ui, const char *label, const char *id)
{
  bool clicked = false;
  ui.BeginRow();
    ui.SetID(id);
    ui.SetPointerCursor();
    ui.SetPadding(6, 4);
    if (ui.IsHovered()) {
      ui.SetColor(0x444444FF);
    } else {
      ui.SetColor(0x333333FF);
    }
    ui.SetBorder(0x555555FF);
    if (ui.IsClicked()) {
      clicked = true;
    }
    ui.MediaText("font.ui", label, 0xCCCCCCFF);
  ui.End();
  return clicked;
}

void PutSidebarView(Redactor &redactor, UiBuilder &ui, SidebarViewKind view)
{
  LspClient *lsp_client;
  switch (view) {
  case SidebarViewKind::FILE_TREE:
    ui.SetPadding(10, 10);
    if (redactor.file_tree.has_value()) {
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetID("FileTree");
        ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
        ui.SetInteractive(false); // scroll container must not steal hover from child rows
        PutFileTree(redactor, ui, *redactor.file_tree, *redactor.file_tree->GetRoot());
      ui.End();
    } else {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.MediaText("font.ui", "No project is open", 0xFFFFFFFF);
        ui.Spring(1);
        if (Button(ui, "Open something")) {
          OpenFolderDialog(redactor);
        }
      ui.End();
    }
    break;
  case SidebarViewKind::DOCTOR:
    ui.SetPadding(10, 10);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetID("Doctor");
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);

      lsp_client = redactor.GetEditor() ? redactor.GetEditor()->GetLSP() : nullptr;
      // print lsp diagnostics
      if (!lsp_client || lsp_client->diagnostics.empty()) {
        ui.MediaText("font.ui", "No diagnostics available", 0xFFFFFFFF);
      } else {
        int i = 0;
        for (const auto & diag : lsp_client->diagnostics) {
          char diagnostic[1024];
          
          const char* prefix = "";
          Uint32 color = 0xFFFFFFFF;
          if (diag.severity == 1) { prefix = "✕ "; color = 0xFF6666FF; } // Error
          else if (diag.severity == 2) { prefix = "⚠ "; color = 0xFFCC66FF; } // Warning
          else if (diag.severity == 3) { prefix = "ℹ "; color = 0x66CCFFFF; } // Info
          else if (diag.severity == 4) { prefix = "💡 "; color = 0xAAAAAAFF; } // Hint
          
          snprintf(diagnostic, sizeof(diagnostic), "%s(Ln %zu): %s",
                   prefix, diag.line_start + 1, diag.msg.c_str());
                   
          ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("diag_%d", i++).data);
          ui.SetInteractive(true);
          ui.SetPointerCursor();
          ui.SetPadding(4, 4);
          if (ui.IsHovered()) ui.SetColor(0xFFFFFF22);
          ui.MediaText("font.ui", diagnostic, color);
          if (ui.IsClicked() && redactor.GetEditor()) {
            redactor.GetEditor()->cursor_a = { (int)diag.line_start, (int)diag.col_start };
            redactor.GetEditor()->cursor_b = { (int)diag.line_end, (int)diag.col_end };
            redactor.GetEditor()->CenterScrollToCursor();
          }
          ui.End();
        }
      }

      ui.MediaText("font.ui", "Profiling", 0x999999FF);
      Doctor::IterProfileStats([&](const Doctor::ProfileStat &stat) {
        char line[256];
        snprintf(line, sizeof(line), "%s: last %.2fms avg %.2fms max %.2fms (n=%zu)",
                 stat.name.c_str(), stat.last_us/1000.0, stat.avg_us/1000.0,
                 stat.max_us/1000.0, stat.count);
        ui.MediaText("font.ui", line, 0xFFFFFFFF);
      });

      ui.MediaText("font.ui", "Recent Logs", 0x999999FF);
      Doctor::IterLogs([&](const Doctor::Log &log) {
        Uint32 color = 0xFFFFFFFF;
        switch (log.typ) {
          case Doctor::Logt::ERROR:
          case Doctor::Logt::FATAL:   color = 0xFF6666FF; break;
          case Doctor::Logt::WARNING: color = 0xFFCC66FF; break;
          case Doctor::Logt::INFO:    color = 0xFFFFFFFF; break;
        }
        ui.MediaText("font.ui", log.msg.c_str(), color);
      });
    ui.End();
    break;
  case SidebarViewKind::EXTENSIONS:
    if (redactor.ext_host.extensions.size() == 0) {
      ui.SetPadding(10, 10);
      ui.MediaText("font.ui", "No extensions found", 0xFFFFFFFF);
    }

    for (Ext &ext : redactor.ext_host.extensions) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(10, 10);
        ui.BeginColumn();
          ui.SetPadding(20, 10);
          ui.MediaImage("img.icons.extensions", 32, 0xFFFFFFFF);
        ui.End();
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.MediaText("font.ui", ext.name, 0xFFFFFFFF);
          ui.Spring(1.0f);
          ui.MediaText("font.ui", ext.path, 0x999999FF);
        ui.End();
        ui.SetBorder(0, 0x444444FF, 0, 0);
      ui.End();
    }
    break;
  case SidebarViewKind::GIT:
    {
      ui.SetPadding(10, 10);
      std::string search_dir = ".";
      if (redactor.file_tree.has_value() && redactor.file_tree->GetRoot()) {
        search_dir = redactor.file_tree->GetRoot()->path.string();
      }
      auto repo_opt = GitService::DetectRepo(search_dir);
      if (!repo_opt.has_value()) {
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.MediaText("font.ui", "Not a git repository", 0xAAAAAAFF);
        ui.End();
      } else {
        std::string repo_root = *repo_opt;
        redactor.git.info = GitService::GetRepoInfo(repo_root);

        // Branch header and Stage All button
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(4, 4);
          ui.MediaText("font.ui", TempStringBuf::Fmt("Branch: %s", redactor.git.info.current_branch.c_str()), 0x88CCFFFF);
          ui.Spring(1);
          if (Button(ui, "Stage All")) {
            GitService::StageAll(repo_root);
            redactor.git.info = GitService::GetRepoInfo(repo_root);
          }
        ui.End();

        // Commit box
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(4, 4);
            if (redactor.git.commit_buf.Render(ui, "Commit message...", true)) {
              redactor.git.commit_input_active = true;
            }

          ui.BeginRow();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(0, 4);
            if (Button(ui, "Commit")) {
              if (!redactor.git.commit_buf.buf.empty()) {
                GitService::Commit(repo_root, redactor.git.commit_buf.buf.c_str());
                redactor.git.commit_buf.buf.clear(); redactor.git.commit_buf.cursor = 0;
                redactor.git.commit_input_active = false;
                redactor.git.info = GitService::GetRepoInfo(repo_root);
                for (auto &ed : redactor.editor_controller.editors) {
                  if (ed) ed->RefreshGitBaseline();
                }
              }
            }
          ui.End();
        ui.End();

        // Changed files list
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(0, 6);
          ui.MediaText("font.ui", "Changes:", 0xFFFFFFFF);
        ui.End();

        if (redactor.git.info.status_files.empty()) {
          ui.BeginRow();
            ui.SetPadding(4, 2);
            ui.MediaText("font.ui", "Working tree clean", 0x88FF88FF);
          ui.End();
        } else {
          ui.BeginColumn();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
            ui.SetInteractive(false); // scroll container must not steal hover from child rows
          for (auto &st : redactor.git.info.status_files) {
            ui.BeginRow();
              ui.SetID(st.path + (st.is_staged ? "_staged" : "_unstaged"));
              ui.SetDims(ui.DimProp(1), ui.DimAuto());
              ui.SetPadding(4, 2);
              if (ui.IsHovered()) ui.SetColor(0x444444FF);

              const char *prefix = st.is_staged ? "[S]" : "[U]";
              Rgba color = st.is_staged ? 0x88FF88FF : (st.state == GitFileStatus::State::UNTRACKED ? 0xFF8888FF : 0xFFFF88FF);
              ui.MediaText("font.ui", prefix, color);
              ui.BeginRow(); ui.SetDims(ui.DimPx(6), ui.DimAuto()); ui.End();
              ui.MediaText("font.ui", st.path, 0xFFFFFFFF);
              ui.Spring(1);

              if (Button(ui, st.is_staged ? "-" : "+")) {
                if (st.is_staged) {
                  GitService::UnstageFile(repo_root, st.path);
                } else {
                  GitService::StageFile(repo_root, st.path);
                }
                redactor.git.info = GitService::GetRepoInfo(repo_root);
              }
              if (Button(ui, "Diff")) {
                std::string file_diff = GitService::GetFileDiff(repo_root, st.path, st.is_staged);
                if (!file_diff.empty()) {
                  try {
                    auto parsed = DiffParse(file_diff);
                    auto [buf, ds] = DiffVisualize(parsed);
                    auto diff_ed = std::make_unique<Editor>(*redactor.lsp_service, redactor.hl, redactor.res.pack, redactor.ext_registry);
                    diff_ed->is_diff = true;
                    diff_ed->buffer = std::move(buf);
                    diff_ed->diff_segments = ds;
                    diff_ed->file_target.is_file = true;
                    diff_ed->file_target.filename = st.path + ".diff";
                    diff_ed->Focus();
                    redactor.editor_controller.editors.push_back(std::move(diff_ed));
                    redactor.editor_controller.selected_editor = redactor.editor_controller.editors.size() - 1;
                  } catch (const std::exception &e) {
                    redactor.error_view.Error("Diff Error", e.what());
                  }
                }
              }
            ui.End();
          }
          ui.End();
        }

        // Recent commits list
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(0, 8);
          ui.MediaText("font.ui", "History:", 0xFFFFFFFF);
        ui.End();

        for (auto &c : redactor.git.info.recent_commits) {
          ui.BeginColumn();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(4, 2);
            ui.SetBorder(0, 0x444444FF, 0, 0);
            ui.BeginRow();
              ui.MediaText("font.ui", c.short_hash, 0xFFAA44FF);
              ui.BeginRow(); ui.SetDims(ui.DimPx(6), ui.DimAuto()); ui.End();
              if (Button(ui, "View")) {
                std::string commit_diff = GitService::GetCommitDiff(repo_root, c.hash);
                if (!commit_diff.empty()) {
                  try {
                    auto [buf, ds] = DiffVisualizeRaw(commit_diff);
                    auto diff_ed = std::make_unique<Editor>(*redactor.lsp_service, redactor.hl, redactor.res.pack, redactor.ext_registry);
                    diff_ed->is_diff = true;
                    diff_ed->buffer = std::move(buf);
                    diff_ed->diff_segments = ds;
                    diff_ed->file_target.is_file = false;
                    diff_ed->file_target.filename = "Commit " + c.short_hash;
                    diff_ed->Focus();
                    redactor.editor_controller.editors.push_back(std::move(diff_ed));
                    redactor.editor_controller.selected_editor = redactor.editor_controller.editors.size() - 1;
                  } catch (const std::exception &e) {
                    redactor.error_view.Error("Commit Error", e.what());
                  }
                }
              }
              ui.Spring(1);
              ui.MediaText("font.ui", c.date, 0x888888FF);
            ui.End();
            ui.MediaText("font.ui", c.summary, 0xCCCCCCFF);
          ui.End();
        }
      }
    }
    break;
  case SidebarViewKind::SHORTCUTS:
    redactor.shortcut_view.Display(ui);
    break;
  case SidebarViewKind::SEARCH: {
    ui.SetPadding(10, 10);
    SearchView &sv = redactor.search_view;

    // Search Mode Switcher: Text vs AI Semantic
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(2, 2);
      if (PutTextBtn(ui, "Text", "btn_search_text")) {
        sv.kind = SearchKind::TEXT;
        Buffer *buf = redactor.GetEditor() ? &redactor.GetEditor()->buffer : nullptr;
        sv.Execute(buf);
      }
      ui.InsertGap(6, 0);
      if (PutTextBtn(ui, "AI Semantic", "btn_search_semantic")) {
        sv.kind = SearchKind::SEMANTIC;
        sv.ExecuteSemantic(redactor.llm_service.retriever);
      }
      ui.InsertGap(8, 0);
      if (sv.kind == SearchKind::SEMANTIC) {
        std::string stats = std::string(TempStringBuf::Fmt("%zu chunks", redactor.llm_service.retriever.GetChunkCount()).data);
        ui.MediaText("font.ui", stats, 0x9ECE6AFF);
      }
    ui.End();

    ui.InsertGap(0, 6);

    // Search query input row
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetID("search_input");
      ui.SetColor(sv.input_focused ? 0x555555FF : 0x3A3A3AFF);
      ui.SetBorder(sv.input_focused ? 0x6688CCFF : 0x444444FF);
      if (ui.IsHovered()) {
        ui.SetColor(0x4A4A4AFF);
      }
      if (ui.IsClicked()) {
        sv.input_focused = true;
        sv.path_focused = false;
      }
      ui.SetPadding(8, 4);
      if (sv.query.empty() && !sv.input_focused) {
        const char *hint = (sv.kind == SearchKind::SEMANTIC) ? "Describe what to find..." : "Type to search...";
        ui.MediaText("font.ui", hint, 0x888888FF);
      } else {
        TempStringBuf display_text;
        if (sv.input_focused) {
          snprintf(display_text.data, sizeof(display_text.data), "%s|", sv.query.c_str());
        } else {
          snprintf(display_text.data, sizeof(display_text.data), "%s", sv.query.c_str());
        }
        ui.MediaText("font.ui", display_text.data, 0xFFFFFFFF);
      }
    ui.End();

    ui.InsertGap(0, 4);

    if (sv.kind == SearchKind::TEXT) {
    // Path input row — shows project root when set, placeholder when file-only search
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetID("search_path");
      ui.SetColor(sv.path_focused ? 0x555555FF : 0x3A3A3AFF);
      ui.SetBorder(sv.path_focused ? 0x6688CCFF : 0x444444FF);
      if (ui.IsHovered()) {
        ui.SetColor(0x4A4A4AFF);
      }
      if (ui.IsClicked()) {
        sv.path_focused = true;
        sv.input_focused = false;
        // If path is empty and we have a project, fill it with the project root
        if (sv.path.empty() && redactor.file_tree.has_value()) {
          sv.path = redactor.file_tree->GetRoot()->path.string();
        }
      }
      ui.SetPadding(8, 4);
      if (sv.path.empty() && !sv.path_focused) {
        ui.MediaText("font.ui", "Current file (click for project)", 0x888888FF);
      } else {
        // Show path relative to project root
        std::string_view display_path = sv.path;
        std::string project_root;
        if (redactor.file_tree.has_value()) {
          project_root = redactor.file_tree->GetRoot()->path.string();
          if (!project_root.empty() && display_path.substr(0, project_root.size()) == project_root) {
            display_path.remove_prefix(project_root.size());
            if (!display_path.empty() && display_path[0] == '/') {
              display_path.remove_prefix(1);
            }
          }
        }
        TempStringBuf path_display;
        if (display_path.empty()) {
          snprintf(path_display.data, sizeof(path_display.data), "%s", sv.path_focused ? ".|" : ".");
        } else if (sv.path_focused) {
          snprintf(path_display.data, sizeof(path_display.data), "%.*s|", (int)display_path.size(), display_path.data());
        } else {
          snprintf(path_display.data, sizeof(path_display.data), "%.*s", (int)display_path.size(), display_path.data());
        }
        ui.MediaText("font.ui", path_display.data, 0xCCCCCCFF);
      }
    ui.End();

    // Clear path button — lets user go back to current-file search
    if (!sv.path.empty()) {
      ui.InsertGap(0, 2);
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetID("search_clear_path");
        ui.SetPointerCursor();
        ui.SetPadding(8, 2);
        if (ui.IsHovered()) {
          ui.SetColor(0x444444FF);
        }
        if (ui.IsClicked()) {
          sv.path.clear();
          sv.results.clear();
          sv.selected_result = -1;
        }
        ui.MediaText("font.ui", "Clear path (search current file)", 0x888888FF);
      ui.End();
    }
    }

    ui.InsertGap(0, 8);

    // Results count
    {
      TempStringBuf count_text;
      if (sv.results.size() > 100) {
        snprintf(count_text.data, sizeof(count_text.data), "%zu results (showing 100)", sv.results.size());
      } else {
        snprintf(count_text.data, sizeof(count_text.data), "%zu results", sv.results.size());
      }
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPadding(4, 2);
        ui.MediaText("font.ui", count_text.data, 0x999999FF);
      ui.End();
    }

    ui.InsertGap(0, 4);

    // Results list
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetID("search_results");
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      ui.SetInteractive(false); // scroll container must not steal hover from child items

      int max_display = Math::Min((int)sv.results.size(), 100);
      for (int i = 0; i < max_display; i++) {
        SearchResult &result = sv.results[i];
        TempStringBuf result_text;
        if (result.file.empty()) {
          snprintf(result_text.data, sizeof(result_text.data), "%d: %s", result.line, result.text.c_str());
        } else {
          // Show path relative to search root
          std::string_view display_file = result.file;
          if (!sv.path.empty() && display_file.substr(0, sv.path.size()) == sv.path) {
            display_file.remove_prefix(sv.path.size());
            if (!display_file.empty() && display_file[0] == '/') {
              display_file.remove_prefix(1);
            }
          }
          snprintf(result_text.data, sizeof(result_text.data), "%.*s:%d: %s",
                   (int)display_file.size(), display_file.data(), result.line, result.text.c_str());
        }

        TempStringBuf item_id;
        snprintf(item_id.data, sizeof(item_id.data), "sr_%d", i);
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetID(item_id.data);
          ui.SetPointerCursor();
          ui.SetPadding(4, 2);
          if (ui.IsHovered() || i == sv.selected_result) {
            ui.SetColor(0x444444FF);
          }
          if (ui.IsClicked()) {
            sv.selected_result = i;
            // Unfocus search inputs so editor gets keyboard events
            sv.input_focused = false;
            sv.path_focused = false;
            if (!result.file.empty()) {
              TryOpenFile(redactor, result.file);
            }
            Editor *editor = redactor.GetEditor();
            if (editor) {
              int line0 = result.line - 1;  // convert to 0-based
              editor->cursor_a = {line0, result.column};
              editor->cursor_b = {line0, result.column + (int)sv.query.size()};
              // Scroll so the match is visible and centered
              editor->CenterScrollToCursor();
              editor->Focus();
            }
          }
          ui.MediaText("font.ui", result_text.data, 0xCCCCCCFF);
        ui.End();
      }
    ui.End();
    break;
  }
  case SidebarViewKind::SQLITE: {
    redactor.sqlite_view.Draw(redactor, ui, redactor.res.pack);
    break;
  }
  case SidebarViewKind::DEBUGGER: {
    // Debug Controls Toolbar
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(4, 4);
      ui.SetColor(0x282828FF);

      if (redactor.dap.state == DapSessionState::PAUSED) {
        if (PutTextBtn(ui, "Continue", "btn_dap_continue")) {
          redactor.dap.Continue();
        }
      } else if (redactor.dap.state == DapSessionState::RUNNING) {
        if (PutTextBtn(ui, "Pause", "btn_dap_pause")) {
          redactor.dap.Pause();
        }
      } else {
        if (PutTextBtn(ui, "Start", "btn_dap_start")) {
          auto *ed = redactor.GetEditor();
          if (ed && ed->file_target.is_file) {
            redactor.dap.StartDebuggingForFile(ed->file_target.filename);
          }
        }
      }

      if (redactor.dap.state == DapSessionState::PAUSED) {
        if (PutTextBtn(ui, "Next", "btn_dap_next")) {
          redactor.dap.StepOver();
        }
        if (PutTextBtn(ui, "In", "btn_dap_in")) {
          redactor.dap.StepInto();
        }
        if (PutTextBtn(ui, "Out", "btn_dap_out")) {
          redactor.dap.StepOut();
        }
      }

      if (redactor.dap.state == DapSessionState::RUNNING || redactor.dap.state == DapSessionState::PAUSED) {
        if (PutTextBtn(ui, "Stop", "btn_dap_stop")) {
          redactor.dap.StopDebugging();
        }
      }
    ui.End();

    // Session State Status Banner
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 4);
      std::string st_str = "Status: ";
      U32 st_col = 0x888888FF;
      switch (redactor.dap.state) {
        case DapSessionState::IDLE: st_str += "Idle"; st_col = 0x888888FF; break;
        case DapSessionState::INITIALIZING: st_str += "Starting..."; st_col = 0xE0AF68FF; break;
        case DapSessionState::RUNNING: st_str += "Running"; st_col = 0x73DACAFF; break;
        case DapSessionState::PAUSED:
          st_str += "Paused (" + redactor.dap.stopped_reason + ") Line " + std::to_string(redactor.dap.stopped_line);
          st_col = 0xFF9E64FF;
          break;
        case DapSessionState::STOPPED: st_str += "Stopped"; st_col = 0xF7768EFF; break;
      }
      ui.MediaText("font.ui", st_str, st_col);
    ui.End();

    // Call Stack Section
    if (!redactor.dap.stack_frames.empty()) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(6, 2);
        ui.MediaText("font.ui", "CALL STACK", 0xAAAAAAFF);
      ui.End();
      int f_idx = 0;
      for (const auto &frame : redactor.dap.stack_frames) {
        ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("dap_frame_%d", f_idx++));
          ui.SetInteractive(true);
          ui.SetPointerCursor();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(8, 2);
          if (ui.IsHovered()) ui.SetColor(0x334466FF);
          if (ui.IsClicked()) {
            redactor.dap.SelectStackFrame(frame.id);
            if (!frame.file.empty()) {
              redactor.editor_controller.OpenPath(*redactor.lsp_service, redactor.hl, frame.file);
              if (auto *ed = redactor.GetEditor()) {
                ed->cursor_a = {std::max(0, frame.line - 1), std::max(0, frame.column - 1)};
                ed->cursor_b = ed->cursor_a;
                ed->CenterScrollToCursor();
              }
            }
          }
          std::string f_text = frame.name + " (" + FS::GetFileName(frame.file) + ":" + std::to_string(frame.line) + ")";
          U32 f_color = (frame.id == redactor.dap.active_frame_id) ? 0x7AA2F7FF : 0xCCCCCCFF;
          ui.MediaText("font.ui", f_text, f_color);
        ui.End();
      }
    }

    // Variables Section
    if (!redactor.dap.variables.empty()) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(6, 2);
        ui.MediaText("font.ui", "VARIABLES", 0xAAAAAAFF);
      ui.End();
      for (const auto &var : redactor.dap.variables) {
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(8, 2);
          std::string v_text = var.name + " = " + var.value;
          if (!var.type.empty()) v_text += " (" + var.type + ")";
          ui.MediaText("font.ui", v_text, 0x9ECE6AFF);
        ui.End();
      }
    }

    // Breakpoints Section
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 2);
      ui.MediaText("font.ui", "BREAKPOINTS", 0xAAAAAAFF);
    ui.End();
    int bp_idx = 0;
    for (const auto &[file, bps] : redactor.dap.breakpoints) {
      for (const auto &bp : bps) {
        ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("dap_bp_%d", bp_idx++));
          ui.SetInteractive(true);
          ui.SetPointerCursor();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(8, 2);
          if (ui.IsHovered()) ui.SetColor(0x334466FF);
          if (ui.IsClicked()) {
            redactor.editor_controller.OpenPath(*redactor.lsp_service, redactor.hl, file);
            if (auto *ed = redactor.GetEditor()) {
              ed->cursor_a = {std::max(0, bp.line - 1), 0};
              ed->cursor_b = ed->cursor_a;
              ed->CenterScrollToCursor();
            }
          }
          std::string bp_text = "● " + FS::GetFileName(file) + ":" + std::to_string(bp.line);
          ui.MediaText("font.ui", bp_text, 0xF7768EFF);
        ui.End();
      }
    }

    // Debug Console / REPL Section
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 4);
      ui.MediaText("font.ui", "DEBUG CONSOLE / REPL", 0xAAAAAAFF);
      ui.InsertGap(10, 0);
      if (PutTextBtn(ui, "Clear", "btn_dap_clear_console")) {
        redactor.dap.console_output.clear();
      }
    ui.End();

    // Output Log Area
    int out_start = std::max(0, (int)redactor.dap.console_output.size() - 25);
    for (size_t i = out_start; i < redactor.dap.console_output.size(); i++) {
      const auto &line = redactor.dap.console_output[i];
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(6, 1);
        U32 line_col = 0xCCCCCCFF;
        if (line.rfind(">", 0) == 0) line_col = 0x7AA2F7FF;
        else if (line.rfind("=", 0) == 0) line_col = 0x9ECE6AFF;
        else if (line.rfind("[stderr]", 0) == 0 || line.find("Error") != std::string::npos) line_col = 0xF7768EFF;
        else if (line.rfind("[DAP]", 0) == 0) line_col = 0xE0AF68FF;
        ui.MediaText("font.code", line, line_col);
      ui.End();
    }

    // REPL Expression Input
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(4, 4);
      ui.SetColor(0x1F232BFF);
      ui.MediaText("font.code", "> ", 0x7AA2F7FF);
      redactor.dap_repl_input.Render(ui, "Evaluate expression (e.g. x + 1)...", true);
      if (PutTextBtn(ui, "Eval", "btn_dap_eval_btn")) {
        if (!redactor.dap_repl_input.buf.empty()) {
          std::string expr = redactor.dap_repl_input.buf;
          redactor.dap_repl_input.buf.clear();
          redactor.dap_repl_input.cursor = 0;
          redactor.dap.console_output.push_back("> " + expr);
          if (redactor.dap.state == DapSessionState::PAUSED) {
            redactor.dap.EvaluateExpression(expr, [&redactor](const std::string &res) {
              redactor.dap.console_output.push_back("= " + res);
            });
          } else {
            redactor.dap.console_output.push_back("[DAP] Cannot evaluate: debugger is not paused.");
          }
        }
      }
    ui.End();
    break;
  }
  }
}


void PutSidebar(Redactor &redactor, UiBuilder &ui, SidebarViewKind view)
{
  if (!redactor.layout.show_sidebar) {
    return;
  }

  ui.BeginColumn();
    ui.SetDims(ui.DimPx(redactor.layout.sidebar_width), ui.DimProp(1));
    ui.SetColor(0x333333FF);
    ui.SetBorder(0, 0, 0, 0x444444FF);
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());

      ui.BeginRow();
        ui.SetPadding(6, 6);
        Rgba header_text_color = redactor.hl.GetOr(redactor.hl.Map("ui.text"), {0xFFFFFFFF}).color;
        switch (view) {
        case SidebarViewKind::FILE_TREE:
          ui.MediaText("font.ui", "File Tree", header_text_color);
          break;
        case SidebarViewKind::GIT:
          ui.MediaText("font.ui", "Source Control", header_text_color);
          break;
        case SidebarViewKind::DOCTOR:
          ui.MediaText("font.ui", "Doctor", header_text_color);
          break;
        case SidebarViewKind::EXTENSIONS:
          ui.MediaText("font.ui", "Extensions", header_text_color);
          break;
        case SidebarViewKind::SHORTCUTS:
          ui.MediaText("font.ui", "Shortcuts", header_text_color);
          break;
        case SidebarViewKind::SEARCH:
          ui.MediaText("font.ui", "Search", header_text_color);
          break;
        case SidebarViewKind::SQLITE:
          ui.MediaText("font.ui", "SQLite", header_text_color);
          break;
        case SidebarViewKind::DEBUGGER:
          ui.MediaText("font.ui", "Debugger", header_text_color);
          break;
        }
      ui.End();

      ui.Spring(1);

      if (PutIconButton(ui, "img.icons.file_tree", 21, "file_tree", redactor.sidebar_view==SidebarViewKind::FILE_TREE)) {
        redactor.sidebar_view = SidebarViewKind::FILE_TREE;
      }
      if (PutIconButton(ui, "img.icons.git", 21, "git_sidebar", redactor.sidebar_view==SidebarViewKind::GIT)) {
        redactor.sidebar_view = SidebarViewKind::GIT;
      }
      if (PutIconButton(ui, "img.icons.doctor", 21, "doctor", redactor.sidebar_view==SidebarViewKind::DOCTOR)) {
        redactor.sidebar_view = SidebarViewKind::DOCTOR;
      }
      if (PutIconButton(ui, "img.icons.extensions", 21, "extensions", redactor.sidebar_view==SidebarViewKind::EXTENSIONS)) {
        redactor.sidebar_view = SidebarViewKind::EXTENSIONS;
      }
      if (PutIconButton(ui, "img.icons.expand", 21, "shortcuts", redactor.sidebar_view==SidebarViewKind::SHORTCUTS)) {
        redactor.sidebar_view = SidebarViewKind::SHORTCUTS;
      }
      if (PutIconButton(ui, "img.icons.search", 21, "search", redactor.sidebar_view==SidebarViewKind::SEARCH)) {
        redactor.sidebar_view = SidebarViewKind::SEARCH;
      }
      if (PutIconButton(ui, "img.icons.sqlite", 21, "sqlite", redactor.sidebar_view==SidebarViewKind::SQLITE)) {
        redactor.sidebar_view = SidebarViewKind::SQLITE;
      }
      if (PutIconButton(ui, "img.icons.doctor", 21, "debugger_tab", redactor.sidebar_view==SidebarViewKind::DEBUGGER)) {
        redactor.sidebar_view = SidebarViewKind::DEBUGGER;
      }

      ui.SetBorder(0, 0x444444FF, 0, 0);
    ui.End();
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      PutSidebarView(redactor, ui, view);
    ui.End();
  ui.End();
}

void Redactor::OpenFilePicker(FilePickerMode mode, std::string initial_dir)
{
  this->file_picker.mode = mode;
  if (!initial_dir.empty() && FS::IsDir(initial_dir)) {
    this->file_picker.current_dir = initial_dir;
  } else if (this->file_tree.has_value() && this->file_tree->GetRoot()) {
    this->file_picker.current_dir = this->file_tree->GetRoot()->path.string();
  } else {
    std::error_code ec;
    auto cur = std::filesystem::current_path(ec);
    this->file_picker.current_dir = ec ? "." : cur.string();
  }
  this->file_picker.path_input.buf.clear(); this->file_picker.path_input.cursor = 0;
  this->file_picker.path_input.focused = true;
  this->file_picker.selected_index = 0;
}

void Redactor::DisplayFilePicker(UiBuilder &ui)
{
  if (this->file_picker.mode == FilePickerMode::NONE) return;

  auto PickerButton = [&](UiBuilder &ui, const char *label) -> bool {
    bool pressed = false;
    ui.BeginRow();
      ui.SetID(label);
      ui.SetColor(0x3A3A3AFF);
      ui.SetBorder(0x444444FF);
      if (ui.IsHovered()) {
        ui.SetColor(0x555555FF);
      }
      ui.SetPointerCursor();
      pressed = ui.IsClicked();
      ui.SetPadding(10, 5);
      ui.MediaText("font.ui", label, 0xCCCCCCFF);
    ui.End();
    return pressed;
  };

  ui.BeginScreen();
    ui.SetID("file_picker_overlay");
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetColor(0x000000AA);
    ui.SetAlign(0.5f, 0.5f);

    ui.BeginColumn();
      ui.SetID("file_picker_container");
      ui.SetDims(ui.DimPx(650), ui.DimPx(480));
      ui.SetBorder(0x555555FF);
      ui.SetColor(0x222222FF);
      ui.SetPadding(12, 12);

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        std::string title = (this->file_picker.mode == FilePickerMode::OPEN_FILE) ? "Open File (Built-in Picker)" : "Open Folder (Built-in Picker)";
        ui.MediaText("font.ui", title, 0xFFFFFFFF);
        ui.Spring(1.0f);
        if (PickerButton(ui, " X ")) {
          this->file_picker.mode = FilePickerMode::NONE;
        }
      ui.End();

      ui.InsertGap(8, 8);

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetAlign(0.0f, 0.5f);
        if (PickerButton(ui, " [.. Up] ")) {
          std::filesystem::path p(this->file_picker.current_dir);
          if (p.has_parent_path()) {
            this->file_picker.current_dir = p.parent_path().string();
            this->file_picker.path_input.buf.clear(); this->file_picker.path_input.cursor = 0;
          }
        }
        ui.InsertGap(8, 8);
        std::string dir_display = "Location: " + this->file_picker.current_dir;
        ui.MediaText("font.ui", dir_display, 0xCCCCCCFF);
      ui.End();

      ui.InsertGap(8, 8);

      this->file_picker.path_input.Render(ui, "Type path or filter...", true);

      ui.InsertGap(8, 8);

      ui.BeginColumn();
        ui.SetID("file_picker_list");
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        ui.SetColor(0x1A1A1AFF);
        ui.SetBorder(0x333333FF);
        ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
        ui.SetInteractive(false); // scroll container must not steal hover from child rows
        ui.SetPadding(4, 4);

        std::vector<FS::Entry> entries;
        try {
          entries = FS::ListDir(this->file_picker.current_dir);
        } catch (...) {}

        std::string filter_q = this->file_picker.path_input.buf;
        std::vector<FS::Entry> filtered;
        for (auto &e : entries) {
          std::string name = FS::GetFileName(e.path);
          if (!filter_q.empty()) {
            if (name.find(filter_q) == std::string::npos) continue;
          }
          filtered.push_back(e);
        }

        std::sort(filtered.begin(), filtered.end(), [](const FS::Entry &a, const FS::Entry &b) {
          if (a.is_dir != b.is_dir) return a.is_dir > b.is_dir;
          return a.path < b.path;
        });

        for (auto &entry : filtered) {
          std::string name = FS::GetFileName(entry.path);
          ui.BeginRow();
            ui.SetID(entry.path);
            ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
            ui.SetPadding(4, 4);
            if (ui.IsHovered()) {
              ui.SetColor(0x333333FF);
            }
            ui.SetPointerCursor();
            if (entry.is_dir) {
              ui.MediaImage("img.icons.expand", 16, 0xFFD700FF);
              ui.InsertGap(6, 6);
              ui.MediaText("font.ui", name + "/", 0xFFFFFFFF);
            } else {
              ui.MediaImage("img.icons.open_file", 16, 0xAAAAAAFF);
              ui.InsertGap(6, 6);
              ui.MediaText("font.ui", name, 0xDDDDDDFF);
            }

            if (ui.IsClicked()) {
              if (entry.is_dir) {
                this->file_picker.current_dir = entry.path;
                this->file_picker.path_input.buf.clear(); this->file_picker.path_input.cursor = 0;
              } else {
                if (this->file_picker.mode == FilePickerMode::OPEN_FILE) {
                  OpenFile(*this, entry.path);
                  this->file_picker.mode = FilePickerMode::NONE;
                }
              }
            }
          ui.End();
        }
      ui.End();

      ui.InsertGap(8, 8);

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetAlign(1.0f, 0.5f);
        if (this->file_picker.mode == FilePickerMode::OPEN_FOLDER) {
          if (PickerButton(ui, "Select This Folder")) {
            OpenFile(*this, this->file_picker.current_dir);
            this->file_picker.mode = FilePickerMode::NONE;
          }
          ui.InsertGap(8, 8);
        }
        if (!this->file_picker.path_input.buf.empty()) {
          std::string target_path = (std::filesystem::path(this->file_picker.current_dir) / this->file_picker.path_input.buf).string();
          if (!FS::IsDir(target_path) && FS::IsDir(this->file_picker.path_input.buf)) {
            target_path = this->file_picker.path_input.buf;
          }
          if (PickerButton(ui, "Open Typed Path")) {
            OpenFile(*this, target_path);
            this->file_picker.mode = FilePickerMode::NONE;
          }
          ui.InsertGap(8, 8);
        }
        if (PickerButton(ui, "Cancel")) {
          this->file_picker.mode = FilePickerMode::NONE;
        }
      ui.End();

    ui.End();
  ui.End();
}

Redactor::Redactor(std::span<char*> args)
{
  this->shortcut_view.Register(Shortcut::Parse("ctrl+S"), "Save");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+O"), "Open");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+N"), "New");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+W"), "Close");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+A"), "Select All");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+C"), "Copy");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+X"), "Cut");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+V"), "Paste");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+Z"), "Undo");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+shift+Z"), "Redo");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+Y"), "Redo");
  this->shortcut_view.Register(Shortcut::Parse("alt+UP"), "Move Line Up");
  this->shortcut_view.Register(Shortcut::Parse("alt+DOWN"), "Move Line Down");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+F"), "Find in Buffer");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+H"), "Find and Replace");
  this->shortcut_view.Register(Shortcut::Parse("F12"), "Go to Definition");
  this->shortcut_view.Register(Shortcut::Parse("shift+F12"), "Find All References");
  this->shortcut_view.Register(Shortcut::Parse("F2"), "Rename Symbol");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+."), "Quick Fix / Code Actions");
  this->shortcut_view.Register(Shortcut::Parse("shift+alt+F"), "Format Document");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+I"), "Hover Information");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+M"), "Toggle Minimap");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+P"), "Quick Open File");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+shift+P"), "Command Palette");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+shift+C"), "Terminal Copy");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+shift+V"), "Terminal Paste");

  SDL_SetAppMetadata("Redactor", "1.0", "com.redactor.redactor");

  AssertSDL(SDL_Init(SDL_INIT_VIDEO), "Couldn't initialize SDL");

  AssertSDL(SDL_CreateWindowAndRenderer("redactor", 1280, 720, SDL_WINDOW_MOUSE_FOCUS|SDL_WINDOW_RESIZABLE|SDL_WINDOW_BORDERLESS, &this->sdl_window, &this->sdl_renderer), "Couldn't create window/renderer");
  SDL_SetRenderVSync(this->sdl_renderer, 1);
  AssertSDL(TTF_Init(), "Couldn't initialize SDL_ttf");
  this->sdl_textengine = TTF_CreateRendererTextEngine(this->sdl_renderer);
  AssertSDL(this->sdl_textengine, "Couldn't create text engine");
  SDL_SetRenderDrawBlendMode(this->sdl_renderer, SDL_BLENDMODE_BLEND);
  SDL_StartTextInput(this->sdl_window);
  SDL_SetWindowMinimumSize(this->sdl_window, 400, 200);
  auto config_result = Config::Load("redactor.toml");

  if (std::holds_alternative<Config::Error>(config_result)) {
    Doctor::LogWarning("Error loading config: %s. Using default config.", std::get<Config::Error>(config_result).c_str());
    this->config = Config{};
  } else {
    this->config = std::move(std::get<Config>(config_result));
  }

  for (const auto &context : this->config.enabled_contexts) {
    Doctor::EnableContext(context);
  }

  this->gfx = GfxRenderer::Create(this->sdl_renderer, this->sdl_window, this->sdl_textengine);
  this->res = ResLoader::Create();
  this->res.AddFont("font.ui", this->config.font_ui, 20);
  this->res.AddFont("font.code", this->config.font_code, 20);
  this->res.AddImage("img.icons", "assets/icons2.png");

  this->res.AddSubImage("img.icons.close",        "img.icons", {64*2,  0, 64, 64});
  this->res.AddSubImage("img.icons.maximize",     "img.icons", {64*1,  0, 64, 64});
  this->res.AddSubImage("img.icons.minimize",     "img.icons", {64*0,  0, 64, 64});
  this->res.AddSubImage("img.icons.sidebar.on",   "img.icons", {64*3,  0, 64, 64});
  this->res.AddSubImage("img.icons.sidebar.off",  "img.icons", {64*4,  0, 64, 64});
  this->res.AddSubImage("img.icons.expand",       "img.icons", {64*5,  0, 64, 64});
  this->res.AddSubImage("img.icons.doctor",       "img.icons", {64*8,  0, 64, 64});
  this->res.AddSubImage("img.icons.file_tree",    "img.icons", {64*11, 0, 64, 64});
  this->res.AddSubImage("img.icons.autocomplete", "img.icons", {64*5,  0, 64, 64});
  this->res.AddSubImage("img.icons.collapse",     "img.icons", {64*0,  0, 64, 64});
  this->res.AddSubImage("img.icons.extensions",   "img.icons", {64*6,  0, 64, 64});
  this->res.AddSubImage("img.icons.term",         "img.icons", {64*7,  0, 64, 64});
  this->res.AddSubImage("img.icons.open_file",    "img.icons", {64*9,  0, 64, 64});
  this->res.AddSubImage("img.icons.search",       "img.icons", {64*13, 0, 64, 64});
  this->res.AddSubImage("img.icons.sqlite",       "img.icons", {64*14, 0, 64, 64});
  this->res.AddSubImage("img.icons.git",          "img.icons", {64*15, 0, 64, 64});
  this->res.AddSubImage("img.icons.open_empty",   "img.icons", {64*5,  0, 64, 64});
  this->res.AddSubImage("img.icons.open_dir",     "img.icons", {64*10, 0, 64, 64});
  this->res.AddSubImage("img.icons.info",         "img.icons", {64*12, 0, 64, 64});
  this->res.AddSubImage("img.icons.error",        "img.icons", {64*2, 0, 64, 64});
  this->res.AddSubImage("img.icons.warning",      "img.icons", {64*8, 0, 64, 64});

  this->res.AddImage("img.logo", "assets/logo.png");
  this->res.Load(this->sdl_renderer);
  this->focus = FocusManager::Create();
  this->editor_controller.SetResources(this->res.pack);
  this->editor_controller.SetExtensionRegistry(this->ext_registry);

  this->scale = this->config.ui_scale;
  this->font_scale = 1.0;
  this->ext_host.LoadDirectoryWithRegistry("extensions", &this->commands);
  this->lsp_service = new LspService({
    {"clangd",
      {{".c", "c"}, {".cpp", "cpp"}, {".h", "cpp"}, {".hpp", "cpp"}, {".cxx", "cpp"}, {".cc", "cpp"}},
      {"clangd"}},
    {"vtsls",
      {{".ts", "typescript"}, {".tsx", "typescriptreact"}, {".js", "javascript"}, {".jsx", "javascriptreact"}},
  #ifdef _WIN32
      {"cmd", "/C", "vtsls", "--stdio"}},
  #else
      {"vtsls", "--stdio"}},
  #endif
  });

  TermColorscheme term_colorscheme = {};
  auto term_colorscheme_result = this->config.GetTermColorscheme();
  if (std::holds_alternative<Config::Error>(term_colorscheme_result)) {
    Doctor::LogWarning("Error loading colorscheme for terminal: %s", std::get<Config::Error>(term_colorscheme_result).c_str());
  } else {
    term_colorscheme = std::get<TermColorscheme>(term_colorscheme_result);
  }

  this->hl = HighlightScopes(this->config.GetHighlightScopes());

  // Register built-in language extensions
  this->ext_registry.Register({".cpp", ".c", ".h", ".hpp", ".cxx", ".cc"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::CPP));
  this->ext_registry.Register({".ts", ".js", ".tsx", ".jsx", ".mts", ".mjs"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::JSTS));
  this->ext_registry.Register({".html", ".htm"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::HTML));
  this->ext_registry.Register({".py", ".pyw", ".pyi"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::PYTHON));
  this->ext_registry.Register({".php", ".phtml", ".php3", ".php4", ".php5", ".php7", ".php8", ".phps"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::PHP));
  this->ext_registry.Register({".um"},
      std::make_unique<UmkaExtension>());
  this->ext_registry.Register({".md", ".markdown"},
      std::make_unique<TreeSitterExtension>(TreeSitter::Language::MARKDOWN, true));
  this->ext_registry.Register({".sql"},
      std::make_unique<SqlExtension>(&this->sqlite_view));
  this->ext_registry.Register({}, std::make_unique<PlainTextExtension>());

  RegisterBuiltinCommands(*this);

  this->CreateTerminal();

  TryOpenFile(*this, "");

  SDL_SetWindowHitTest(this->sdl_window, HitTest, this);

  this->cursor_default = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
  this->cursor_ew_resize = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE);
  this->cursor_ns_resize = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE);
  this->cursor_text = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
  this->cursor_pointer = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);

  for (size_t i = 1; i < args.size(); i++) {
    std::string_view arg = args[i];
    if (arg == "--screenshot-and-exit" && i + 1 < args.size()) {
      this->screenshot_and_exit_path = args[i + 1];
      i++;
    } else if (arg == "--open-home") {
      this->editor_controller.OpenHome(*this->lsp_service, this->hl);
    } else if (arg == "--open-settings") {
      this->editor_controller.OpenSettings(*this->lsp_service, this->hl);
    } else if (arg == "--open-sqlite" && i + 1 < args.size()) {
      std::string db_path = args[i + 1];
      this->sqlite_view.db_path = db_path;
      this->sqlite_view.Connect(db_path);
      this->layout.show_sidebar = true;
      this->sidebar_view = SidebarViewKind::SQLITE;
      i++;
    } else {
      std::string path(arg);
      if (FS::IsDir(path)) {
        Doctor::LogInfo("Root dir: %s\n", path.c_str());
        this->file_tree = FileTree(path);
        this->crash_recovery.Init(path);
        this->editor_controller.crash_recovery = &this->crash_recovery;
        this->layout.show_sidebar = true;
        this->sidebar_view = SidebarViewKind::FILE_TREE;
      } else {
        Doctor::LogInfo("File: %s\n", path.c_str());
        this->open_file_que.Send({(U8*)path.data(), path.size()});
      }
    }
  }

  SetupClaudeBridge(*this);
  std::string ws_dir = ".";
  if (this->file_tree.has_value() && this->file_tree->GetRoot()) {
    ws_dir = this->file_tree->GetRoot()->path.string();
  }
  this->claude_bridge.Start(ws_dir);
  this->llm_service.Init(this->config.llm);
  if (this->file_tree.has_value()) {
    std::string fts_path = ws_dir + "/.redactor_index.db";
    this->llm_service.retriever.InitFts(fts_path);
    this->IndexWorkspaceForAi(ws_dir);
  }
}

void Redactor::IndexWorkspaceForAi(const std::string &root_path)
{
  Doctor::LogInfo("AI Search: Starting background indexing of %s", root_path.c_str());
  this->job_pool.Enqueue([this, root_path]() {
    this->llm_service.retriever.IndexDirectory(root_path);
    Doctor::LogInfo("AI Search: Indexing finished: %zu chunks (%zu files) indexed.",
                    this->llm_service.retriever.GetChunkCount(),
                    this->llm_service.retriever.GetIndexedFileCount());
  });
}

Redactor::~Redactor()
{
  llm_service.Stop();
  claude_bridge.Stop();
  open_file_que.Del();
  delete lsp_service;
  terminals.clear();
  terminal_ui = nullptr;

  SDL_DestroyCursor(cursor_default);
  SDL_DestroyCursor(cursor_ew_resize);
  SDL_DestroyCursor(cursor_ns_resize);
  SDL_DestroyCursor(cursor_text);
  SDL_DestroyCursor(cursor_pointer);

  this->persistent_gfx_buffer.Destroy();
  SDL_DestroyRenderer(sdl_renderer);
  SDL_DestroyWindow(sdl_window);
}

static std::string BuildShortcutString(const SDL_KeyboardEvent &key)
{
  std::string s;
  if (key.mod & SDL_KMOD_CTRL) s += "Ctrl+";
  if (key.mod & SDL_KMOD_ALT) s += "Alt+";
  if (key.mod & SDL_KMOD_SHIFT) s += "Shift+";
  const char *name = SDL_GetKeyName(key.key);
  if (name && name[0]) s += name;
  return s;
}

auto Redactor::Event(SDL_Event &event) -> SDL_AppResult
{
  // Keybinding capture for settings view
  if (this->settings_view.waiting_for_key && event.type == SDL_EVENT_KEY_DOWN) {
    if (event.key.key == SDLK_ESCAPE) {
      this->settings_view.waiting_for_key = false;
      this->settings_view.editing_command_id.clear();
    } else {
      std::string shortcut = BuildShortcutString(event.key);
      this->config.keybindings[this->settings_view.editing_command_id] = shortcut;
      this->config.Save("redactor.toml");
      this->settings_view.waiting_for_key = false;
      this->settings_view.editing_command_id.clear();
    }
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_QUIT) {
    if (this->editor_controller.IsDirty()) {
      this->unsaved.exit = true;
      return SDL_APP_CONTINUE;
    }
    return SDL_APP_SUCCESS;
  }

  if (event.type == SDL_EVENT_WINDOW_RESIZED) {
    this->gfx.Resize();
  }

  // Drag resize for sidebar and terminal
  constexpr F32 DRAG_ZONE = 5.0f;
  constexpr F32 MIN_FRACTION = 0.10f;
  constexpr F32 MAX_FRACTION = 0.80f;

  if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_TEXT_INPUT) {
    SDL_HideCursor();
  }

  if (event.type == SDL_EVENT_MOUSE_MOTION) {
    SDL_ShowCursor();

    F32 mx = event.motion.x;
    F32 my = event.motion.y;
    this->focus.EventMouseMove(mx, my);

    // Handle active drag
    if (this->layout.dragging_sidebar) {
      int window_w, window_h;
      SDL_GetWindowSize(this->sdl_window, &window_w, &window_h);
      F32 new_width = mx / this->scale;
      F32 max_width = (window_w / this->scale) * MAX_FRACTION;
      F32 min_width = (window_w / this->scale) * MIN_FRACTION;
      if (new_width < min_width * 0.5f) {
        // Dragged below half of minimum -> will hide on release
        this->layout.sidebar_width = min_width * 0.5f;
      } else {
        this->layout.sidebar_width = Math::Clamp(new_width, min_width, max_width);
      }
      SDL_SetCursor(this->cursor_ew_resize);
    } else if (this->layout.dragging_terminal) {
      int window_w, window_h;
      SDL_GetWindowSize(this->sdl_window, &window_w, &window_h);
      F32 new_height = (window_h - my) / this->scale;
      F32 max_height = (window_h / this->scale) * MAX_FRACTION;
      F32 min_height = (window_h / this->scale) * MIN_FRACTION;
      if (new_height < min_height * 0.5f) {
        this->layout.terminal_height = min_height * 0.5f;
      } else {
        this->layout.terminal_height = Math::Clamp(new_height, min_height, max_height);
      }
      SDL_SetCursor(this->cursor_ns_resize);
    } else if (this->layout.dragging_dock_divider) {
      DockNode *node = this->dock.FindNode(this->layout.dock_drag_node_id);
      if (node) {
        float new_ratio = 0.5f;
        if (node->split == DockSplitDirection::HORIZONTAL && node->computed_rect.w > 0) {
          new_ratio = (mx / this->scale - node->computed_rect.x) / node->computed_rect.w;
          SDL_SetCursor(this->cursor_ew_resize);
        } else if (node->split == DockSplitDirection::VERTICAL && node->computed_rect.h > 0) {
          new_ratio = (my / this->scale - node->computed_rect.y) / node->computed_rect.h;
          SDL_SetCursor(this->cursor_ns_resize);
        }
        node->ratio = std::clamp(new_ratio, 0.1f, 0.9f);
      }
    } else {
      // Check hover over drag zones for cursor
      bool on_sidebar_edge = this->layout.show_sidebar
        && mx >= this->layout.sidebar_edge_x - DRAG_ZONE
        && mx <= this->layout.sidebar_edge_x + DRAG_ZONE;
      bool on_terminal_edge = this->layout.show_term
        && my >= this->layout.terminal_edge_y - DRAG_ZONE
        && my <= this->layout.terminal_edge_y + DRAG_ZONE
        && mx >= this->layout.terminal_left_x
        && mx <= this->layout.terminal_right_x;

      auto *editor = this->GetEditor();
      bool on_minimap = editor && this->minimap.show && this->minimap.rect.w > 0
        && mx >= this->minimap.rect.x && mx <= this->minimap.rect.x + this->minimap.rect.w
        && my >= this->minimap.rect.y && my <= this->minimap.rect.y + this->minimap.rect.h;
      bool on_editor = editor
        && mx >= editor->rect.x && mx <= editor->rect.x + editor->rect.w
        && my >= editor->rect.y && my <= editor->rect.y + editor->rect.h
        && !on_minimap;
      bool on_terminal = this->layout.show_term
        && mx >= this->layout.terminal_left_x && mx <= this->layout.terminal_right_x
        && my >= this->layout.terminal_edge_y && my <= this->layout.terminal_bottom_y;

      bool wants_pointer = false;
      if (this->focus.hovered_element_hash != 0) {
        FocusElement *hovered = this->focus.Get(this->focus.hovered_element_hash);
        if (hovered && hovered->pointer_cursor) {
          wants_pointer = true;
        }
      }

      auto dock_hit = this->dock.FindDividerAt(mx / this->scale, my / this->scale, DRAG_ZONE);

      if (wants_pointer || (this->action_menu.open && this->action_menu.hovered) || (this->file_switcher.open && this->file_switcher.hovered)) {
        SDL_SetCursor(this->cursor_pointer);
      } else if (dock_hit) {
        SDL_SetCursor(dock_hit->direction == DockSplitDirection::HORIZONTAL ? this->cursor_ew_resize : this->cursor_ns_resize);
      } else if (on_sidebar_edge) {
        SDL_SetCursor(this->cursor_ew_resize);
      } else if (on_terminal_edge) {
        SDL_SetCursor(this->cursor_ns_resize);
      } else if (on_editor || on_terminal) {
        SDL_SetCursor(this->cursor_text);
      } else {
        SDL_SetCursor(this->cursor_default);
      }
    }
  }

  if (event.type == SDL_EVENT_MOUSE_WHEEL) {
    this->focus.EventMouseWheel(event.wheel.y);
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
    this->search_view.input_focused = false;
    this->search_view.path_focused = false;
    this->sqlite_view.db_path_focused = false;
    this->sqlite_view.query_focused = false;
    this->sqlite_view.table_filter_focused = false;
    this->git.commit_input_active = false;
    this->search.buf.focused = false;
    this->search.replace_buf.focused = false;
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
    F32 mx = event.button.x;
    F32 my = event.button.y;

    bool on_sidebar_edge = this->layout.show_sidebar
      && mx >= this->layout.sidebar_edge_x - DRAG_ZONE
      && mx <= this->layout.sidebar_edge_x + DRAG_ZONE;
    bool on_terminal_edge = this->layout.show_term
      && my >= this->layout.terminal_edge_y - DRAG_ZONE
      && my <= this->layout.terminal_edge_y + DRAG_ZONE
      && mx >= this->layout.terminal_left_x
      && mx <= this->layout.terminal_right_x;

    auto dock_div = this->dock.FindDividerAt(mx / this->scale, my / this->scale, DRAG_ZONE);
    if (dock_div) {
      this->layout.dragging_dock_divider = true;
      this->layout.dock_drag_node_id = dock_div->node_id;
    } else if (on_sidebar_edge) {
      this->layout.dragging_sidebar = true;
    } else if (on_terminal_edge) {
      this->layout.dragging_terminal = true;
    } else {
      this->focus.EventMouseDown(event.button.clicks);
    }
  }

  if (event.type == SDL_EVENT_DROP_FILE) {
    if (event.drop.data) {
      OpenFile(*this, event.drop.data);
    }
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
    if (this->layout.dragging_sidebar) {
      int window_w, window_h;
      SDL_GetWindowSize(this->sdl_window, &window_w, &window_h);
      F32 min_width = (window_w / this->scale) * MIN_FRACTION;
      if (this->layout.sidebar_width < min_width) {
        this->layout.show_sidebar = false;
        this->layout.sidebar_width = 400;
      }
      this->layout.dragging_sidebar = false;
      SDL_SetCursor(this->cursor_default);
    } else if (this->layout.dragging_terminal) {
      int window_w, window_h;
      SDL_GetWindowSize(this->sdl_window, &window_w, &window_h);
      F32 min_height = (window_h / this->scale) * MIN_FRACTION;
      if (this->layout.terminal_height < min_height) {
        this->layout.show_term = false;
        this->layout.terminal_height = 300;
        this->terminal_ui->is_focused = false;
        if (this->GetEditor()) {
          this->GetEditor()->is_focused = true;
        }
      }
      this->layout.dragging_terminal = false;
      SDL_SetCursor(this->cursor_default);
    } else if (this->layout.dragging_dock_divider) {
      this->layout.dragging_dock_divider = false;
      this->layout.dock_drag_node_id = 0;
      SDL_SetCursor(this->cursor_default);
    } else {
      this->focus.EventMouseUp();
    }

    if (this->file_tree_drag.is_dragging) {
      if (!this->file_tree_drag.drag_path.empty() && !this->file_tree_drag.drop_target.empty() && this->file_tree.has_value()) {
        this->file_tree->MovePath(this->file_tree_drag.drag_path, this->file_tree_drag.drop_target);
      }
      this->file_tree_drag.is_dragging = false;
      this->file_tree_drag.drag_path.clear();
      this->file_tree_drag.drop_target.clear();
    }
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
    this->context_menu.open = false;
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_RIGHT) {
    this->context_menu.open = true;
    this->context_menu.pos = Vector2f{event.button.x, event.button.y};
    this->context_menu.target_hash = this->focus.GetImmediateHoverHash({event.button.x / this->scale, event.button.y / this->scale});
    this->context_menu.target_path.clear();
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_EQUALS && event.key.mod & SDL_KMOD_CTRL) {
    this->scale += 0.1;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_MINUS && event.key.mod & SDL_KMOD_CTRL) {
    this->scale -= 0.1;
  }

  CommandContext cmd_ctx{*this};

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_S && event.key.mod & SDL_KMOD_CTRL) {
    this->commands.Execute("workbench.action.saveFile", cmd_ctx);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_N && event.key.mod & SDL_KMOD_CTRL) {
    this->commands.Execute("workbench.action.newFile", cmd_ctx);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_O && event.key.mod & SDL_KMOD_CTRL) {
    this->commands.Execute("workbench.action.openFile", cmd_ctx);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_W && event.key.mod & SDL_KMOD_CTRL) {
    this->commands.Execute("workbench.action.closeTab", cmd_ctx);
  }

  // Debugger Shortcuts
  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F5) {
    if (event.key.mod & SDL_KMOD_CTRL && event.key.mod & SDL_KMOD_SHIFT) {
      this->commands.Execute("workbench.action.debug.restart", cmd_ctx);
    } else if (event.key.mod & SDL_KMOD_SHIFT) {
      this->commands.Execute("workbench.action.debug.stop", cmd_ctx);
    } else {
      this->commands.Execute("workbench.action.debug.start", cmd_ctx);
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F9) {
    this->commands.Execute("workbench.action.debug.toggleBreakpoint", cmd_ctx);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F10) {
    this->commands.Execute("workbench.action.debug.stepOver", cmd_ctx);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F11) {
    if (event.key.mod & SDL_KMOD_SHIFT) {
      this->commands.Execute("workbench.action.debug.stepOut", cmd_ctx);
    } else {
      this->commands.Execute("workbench.action.debug.stepInto", cmd_ctx);
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_D && (event.key.mod & SDL_KMOD_CTRL) && (event.key.mod & SDL_KMOD_SHIFT)) {
    this->commands.Execute("workbench.action.debug.openSidebar", cmd_ctx);
  }

  // SQLite Shortcuts
  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) && (event.key.mod & SDL_KMOD_CTRL)) {
    if (this->sqlite_view.IsConnected()) {
      this->commands.Execute("workbench.action.sqlite.executeQuery", cmd_ctx);
      return SDL_APP_CONTINUE;
    }
  }

  // AI Shortcuts
  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_I && (event.key.mod & SDL_KMOD_CTRL)) {
    this->commands.Execute("editor.action.aiEdit", cmd_ctx);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_RIGHT && (event.key.mod & SDL_KMOD_ALT)) {
    this->commands.Execute("editor.action.acceptGhostWord", cmd_ctx);
  }

  if (this->ai_edit.open) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->ai_edit.open = false;
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->ai_edit.show_diff_preview) {
          auto *editor = this->GetEditor();
          if (editor) {
            editor->buffer.Remove(this->ai_edit.target_range);
            editor->buffer.Insert(this->ai_edit.target_range.from, this->ai_edit.proposed_code);
            editor->cursor_a = this->ai_edit.target_range.from;
            editor->cursor_b = editor->cursor_a;
          }
          this->ai_edit.open = false;
          return SDL_APP_CONTINUE;
        } else if (!this->ai_edit.is_generating && !this->ai_edit.input.buf.empty()) {
          auto *editor = this->GetEditor();
          std::string fn = editor ? editor->file_target.filename : "";
          std::string lang = "";
          this->ai_edit.is_generating = true;
          this->ai_edit.request_id = this->llm_service.RequestEdit(
            this->ai_edit.input.buf, this->ai_edit.original_code, fn, lang);
          return SDL_APP_CONTINUE;
        }
      }
    }
    if (this->ai_edit.input.focused) {
      if (this->ai_edit.input.HandleEvent(event)) {
        return SDL_APP_CONTINUE;
      }
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_Q && event.key.mod & SDL_KMOD_CTRL) {
    if (this->editor_controller.IsDirty()) {
      this->unsaved.exit = true;
    } else {
      return SDL_APP_SUCCESS;
    }
  }

  if (HandleActionMenuEvent(event)) return SDL_APP_CONTINUE;
  if (HandleFileSwitcherEvent(event)) return SDL_APP_CONTINUE;

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_P && (event.key.mod & SDL_KMOD_CTRL)) {
    if (event.key.mod & SDL_KMOD_SHIFT) {
      this->action_menu.open = !this->action_menu.open;
      if (this->action_menu.open) {
        this->file_switcher.open = false;
        this->action_menu.selected = 0;
        this->action_menu.execute = false;
        this->action_menu.search.buf.clear(); this->action_menu.search.cursor = 0;
        this->action_menu.search.focused = true;
      }
    } else {
      this->file_switcher.open = !this->file_switcher.open;
      if (this->file_switcher.open) {
        this->action_menu.open = false;
        this->file_switcher.selected = 0;
        this->file_switcher.execute = false;
        this->file_switcher.search.buf.clear(); this->file_switcher.search.cursor = 0;
        this->file_switcher.search.focused = true;
        this->file_switcher.indexed_files.clear();
        if (this->file_tree.has_value()) {
          for (const auto &node : this->file_tree->nodes) {
            if (!node.is_directory) {
              this->file_switcher.indexed_files.push_back(node.path.string());
            }
          }
        }
      }
    }
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.key == SDLK_PAGEDOWN || event.key.key == SDLK_TAB) && (event.key.mod & SDL_KMOD_CTRL)) {
    if (!this->editor_controller.editors.empty()) {
      if (event.key.mod & SDL_KMOD_SHIFT) {
        this->editor_controller.selected_editor = (this->editor_controller.selected_editor > 0)
          ? this->editor_controller.selected_editor - 1
          : this->editor_controller.editors.size() - 1;
      } else {
        this->editor_controller.selected_editor = (this->editor_controller.selected_editor + 1) % this->editor_controller.editors.size();
      }
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_M && event.key.mod & SDL_KMOD_CTRL) {
    this->minimap.show = !this->minimap.show;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_K &&
      (event.key.mod & SDL_KMOD_CTRL) && (event.key.mod & SDL_KMOD_ALT)) {
    ClaudeSelectionInfo sel = GetClaudeSelectionInfo(*this);
    if (sel.has_file) {
      this->claude_bridge.NotifyAtMentioned(sel.file, sel.start_line, sel.end_line, sel.text);
    }
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_Z && event.key.mod & SDL_KMOD_ALT) {
    auto *editor = this->GetEditor();
    if (editor) {
      editor->word_wrap = !editor->word_wrap;
      editor->target_scroll_x = 0;
      editor->view.scroll_x = 0;
      editor->target_scroll = 0;
      editor->view.scroll = 0;
    }
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.mod & SDL_KMOD_ALT)) {
    if (event.key.key == SDLK_LEFT) {
      this->NavigateBack();
      return SDL_APP_CONTINUE;
    } else if (event.key.key == SDLK_RIGHT) {
      this->NavigateForward();
      return SDL_APP_CONTINUE;
    }
  }

  if (HandleFileRenameEvent(event)) return SDL_APP_CONTINUE;

  if (HandleFileCreateEvent(event)) return SDL_APP_CONTINUE;

  if (HandleFilePickerEvent(event)) return SDL_APP_CONTINUE;

  if (HandleSearchEvent(event)) return SDL_APP_CONTINUE;

  if (HandleGitCommitEvent(event)) return SDL_APP_CONTINUE;

  if (HandleLspRenameEvent(event)) return SDL_APP_CONTINUE;

  if (HandleLspCodeActionsEvent(event)) return SDL_APP_CONTINUE;

  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) && (event.key.mod & SDL_KMOD_SHIFT)) {
    if (event.key.key == SDLK_T) {
      this->layout.show_term = true;
      this->CreateTerminal();
      if (this->terminal_ui) this->terminal_ui->is_focused = true;
      if (this->GetEditor()) this->GetEditor()->is_focused = false;
      return SDL_APP_CONTINUE;
    }
    if (event.key.key == SDLK_W && this->layout.show_term && this->terminal_ui && this->terminal_ui->is_focused) {
      this->CloseTerminal(this->active_terminal_idx);
      return SDL_APP_CONTINUE;
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F && (event.key.mod & SDL_KMOD_CTRL) && (event.key.mod & SDL_KMOD_SHIFT)) {
    this->layout.show_sidebar = true;
    this->sidebar_view = SidebarViewKind::SEARCH;
    this->search_view.input_focused = true;
    this->search_view.path_focused = false;
    if (this->search_view.path.empty() && this->file_tree.has_value() && this->file_tree->GetRoot()) {
      this->search_view.path = this->file_tree->GetRoot()->path.string();
    }
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.mod & SDL_KMOD_CTRL)) {
    if (event.key.key == SDLK_F && !(event.key.mod & SDL_KMOD_SHIFT)) {
      this->search.show = !this->search.show;
      if (this->search.show) {
        this->search.buf.focused = true;
        this->search.replace_buf.focused = false;
        auto *ed = this->GetEditor();
        if (ed && ed->cursor_a != ed->cursor_b) {
          BufferRange r = { ed->cursor_b, ed->cursor_a };
          if (r.from > r.to) std::swap(r.from, r.to);
          std::string sel = ed->buffer.GetRange(r);
          if (!sel.empty() && sel.find('\n') == std::string::npos) {
            this->search.buf.buf = sel;
            this->search.buf.cursor = sel.size();
          }
        }
        this->UpdateSearchMatches();
      }
      return SDL_APP_CONTINUE;
    }
    if (event.key.key == SDLK_H) {
      this->search.show = true;
      this->search.replace_mode = true;
      this->search.buf.focused = true;
      this->search.replace_buf.focused = false;
      auto *ed = this->GetEditor();
      if (ed && ed->cursor_a != ed->cursor_b) {
        BufferRange r = { ed->cursor_b, ed->cursor_a };
        if (r.from > r.to) std::swap(r.from, r.to);
        std::string sel = ed->buffer.GetRange(r);
        if (!sel.empty() && sel.find('\n') == std::string::npos) {
          this->search.buf.buf = sel;
          this->search.buf.cursor = sel.size();
        }
      }
      this->UpdateSearchMatches();
      return SDL_APP_CONTINUE;
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.mod & SDL_KMOD_CTRL)) {
    if (event.key.key == SDLK_Z) {
      if (event.key.mod & SDL_KMOD_SHIFT) {
        if (this->GetEditor()) this->GetEditor()->Redo();
      } else {
        if (this->GetEditor()) this->GetEditor()->Undo();
      }
    } else if (event.key.key == SDLK_Y) {
      if (this->GetEditor()) this->GetEditor()->Redo();
    } else if (event.key.key == SDLK_I) {
      if (auto *ed = this->GetEditor()) {
        if (ed->show_hover) {
          ed->show_hover = false;
        } else {
          ed->RequestHover();
        }
      }
      return SDL_APP_CONTINUE;
    } else if (event.key.key == SDLK_PERIOD) {
      if (auto *ed = this->GetEditor()) {
        ed->RequestCodeActions();
      }
      return SDL_APP_CONTINUE;
    } else if (event.key.key == SDLK_SPACE && (event.key.mod & SDL_KMOD_SHIFT)) {
      if (auto *ed = this->GetEditor()) {
        ed->RequestSignatureHelp();
      }
      return SDL_APP_CONTINUE;
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.mod & SDL_KMOD_SHIFT) && (event.key.mod & SDL_KMOD_ALT) && event.key.key == SDLK_F) {
    if (auto *ed = this->GetEditor()) {
      ed->RequestFormatting();
    }
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F12) {
    if (auto *ed = this->GetEditor()) {
      if (event.key.mod & SDL_KMOD_SHIFT) {
        ed->RequestReferences();
      } else {
        ed->RequestDefinition();
      }
    }
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F2) {
    if (auto *ed = this->GetEditor()) {
      this->lsp_rename.open = true;
      std::string word = ed->GetWordAtCursor();
      this->lsp_rename.new_name_input.buf = word;
      this->lsp_rename.new_name_input.cursor = word.size();
      this->lsp_rename.new_name_input.focused = true;
    }
    return SDL_APP_CONTINUE;
  }

  // Route events to DAP REPL input when focused
  if (this->dap_repl_input.focused) {
    if (event.type == SDL_EVENT_KEY_DOWN && (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER)) {
      if (!this->dap_repl_input.buf.empty()) {
        std::string expr = this->dap_repl_input.buf;
        this->dap_repl_input.buf.clear();
        this->dap_repl_input.cursor = 0;
        this->dap.console_output.push_back("> " + expr);
        if (this->dap.state == DapSessionState::PAUSED) {
          this->dap.EvaluateExpression(expr, [this](const std::string &res) {
            this->dap.console_output.push_back("= " + res);
          });
        } else {
          this->dap.console_output.push_back("[DAP] Cannot evaluate: debugger is not paused.");
        }
      }
      return SDL_APP_CONTINUE;
    }
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
      this->dap_repl_input.focused = false;
      if (this->GetEditor()) this->GetEditor()->is_focused = true;
      return SDL_APP_CONTINUE;
    }
    if (this->dap_repl_input.HandleEvent(event)) {
      return SDL_APP_CONTINUE;
    }
  }

  // Route events to search input when focused
  if (this->search_view.input_focused) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      this->search_view.query += event.text.text;
      if (this->search_view.path.empty()) {
        Buffer *buf = this->GetEditor() ? &this->GetEditor()->buffer : nullptr;
        if (buf) this->search_view.SearchInBuffer(*buf);
      }
      return SDL_APP_CONTINUE;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_BACKSPACE) {
        if (!this->search_view.query.empty()) {
          this->search_view.query.pop_back();
          if (this->search_view.path.empty()) {
            Buffer *buf = this->GetEditor() ? &this->GetEditor()->buffer : nullptr;
            if (buf) this->search_view.SearchInBuffer(*buf);
          }
        }
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_DOWN) {
        if (!this->search_view.results.empty()) {
          this->search_view.selected_result = (this->search_view.selected_result + 1) % (int)this->search_view.results.size();
        }
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_UP) {
        if (!this->search_view.results.empty()) {
          this->search_view.selected_result = (this->search_view.selected_result > 0)
            ? this->search_view.selected_result - 1
            : (int)this->search_view.results.size() - 1;
        }
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_RETURN) {
        if (this->search_view.selected_result >= 0 && this->search_view.selected_result < (int)this->search_view.results.size()) {
          auto &result = this->search_view.results[this->search_view.selected_result];
          this->search_view.input_focused = false;
          if (!result.file.empty()) {
            TryOpenFile(*this, result.file);
          }
          Editor *editor = this->GetEditor();
          if (editor) {
            int line0 = result.line - 1;
            editor->cursor_a = {line0, result.column};
            editor->cursor_b = {line0, result.column + (int)this->search_view.query.size()};
            editor->CenterScrollToCursor();
            editor->Focus();
          }
        } else {
          if (this->search_view.kind == SearchKind::SEMANTIC) {
            this->search_view.ExecuteSemantic(this->llm_service.retriever);
          } else {
            Buffer *buf = nullptr;
            if (this->GetEditor()) {
              buf = &this->GetEditor()->buffer;
            }
            this->search_view.Execute(buf);
          }
        }
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_TAB) {
        this->search_view.input_focused = false;
        this->search_view.path_focused = true;
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_ESCAPE) {
        this->search_view.input_focused = false;
        return SDL_APP_CONTINUE;
      }
    }
  }

  // Route events to search path input when focused
  if (this->search_view.path_focused) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      this->search_view.path += event.text.text;
      return SDL_APP_CONTINUE;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_BACKSPACE) {
        if (!this->search_view.path.empty()) {
          this->search_view.path.pop_back();
        }
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_RETURN) {
        Buffer *buf = nullptr;
        if (this->GetEditor()) {
          buf = &this->GetEditor()->buffer;
        }
        this->search_view.Execute(buf);
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_TAB) {
        this->search_view.path_focused = false;
        this->search_view.input_focused = true;
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_ESCAPE) {
        this->search_view.path_focused = false;
        return SDL_APP_CONTINUE;
      }
    }
  }

  // Route events to sqlite path input when focused
  if (this->sqlite_view.db_path_focused) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      this->sqlite_view.db_path += event.text.text;
      return SDL_APP_CONTINUE;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_BACKSPACE) {
        if (!this->sqlite_view.db_path.empty()) {
          this->sqlite_view.db_path.pop_back();
        }
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_RETURN) {
        this->sqlite_view.Connect(this->sqlite_view.db_path);
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_TAB) {
        this->sqlite_view.db_path_focused = false;
        this->sqlite_view.query_focused = true;
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_ESCAPE) {
        this->sqlite_view.db_path_focused = false;
        return SDL_APP_CONTINUE;
      }
    }
  }

  // Route events to sqlite query input when focused
  if (this->sqlite_view.query_focused) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      this->sqlite_view.query += event.text.text;
      return SDL_APP_CONTINUE;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_BACKSPACE) {
        if (!this->sqlite_view.query.empty()) {
          this->sqlite_view.query.pop_back();
        }
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_RETURN) {
        this->sqlite_view.ExecuteQuery(*this, this->sqlite_view.query);
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_TAB) {
        this->sqlite_view.query_focused = false;
        this->sqlite_view.db_path_focused = true;
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_ESCAPE) {
        this->sqlite_view.query_focused = false;
        return SDL_APP_CONTINUE;
      }
    }
  }

  // Route events to sqlite table filter input when focused
  if (this->sqlite_view.table_filter_focused) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      this->sqlite_view.table_filter += event.text.text;
      return SDL_APP_CONTINUE;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_BACKSPACE) {
        if (!this->sqlite_view.table_filter.empty()) {
          this->sqlite_view.table_filter.pop_back();
        }
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_RETURN || event.key.key == SDLK_ESCAPE) {
        this->sqlite_view.table_filter_focused = false;
        return SDL_APP_CONTINUE;
      }
    }
  }

  // Minimap click/drag handling
  bool minimap_handled = false;

  if (this->GetEditor() && this->minimap.show && this->minimap.rect.w > 0) {
    auto editor = this->GetEditor();

    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
        event.button.button == SDL_BUTTON_LEFT) {
      SDL_FPoint mp = {event.button.x, event.button.y};

      if (SDL_PointInRectFloat(&mp, &this->minimap.rect)) {
        this->minimap.dragging = true;

        F32 line_height =
          TTF_GetFontSize(this->res.pack.GetFont("font.code")) * 1.5f;
        F32 content_height =
          line_height * editor->buffer.lines.size();

        editor->target_scroll = MinimapMapClick(
          this->minimap.rect,
          event.button.y,
          editor->buffer,
          content_height,
          editor->rect.h
        );

        minimap_handled = true;
      }
    }

    if (event.type == SDL_EVENT_MOUSE_MOTION && this->minimap.dragging) {
      F32 line_height =
        TTF_GetFontSize(this->res.pack.GetFont("font.code")) * 1.5f;
      F32 content_height =
        line_height * editor->buffer.lines.size();

      editor->target_scroll = MinimapMapClick(
        this->minimap.rect,
        event.motion.y,
        editor->buffer,
        content_height,
        editor->rect.h
      );

      minimap_handled = true;
    }

    if (event.type == SDL_EVENT_MOUSE_BUTTON_UP &&
        event.button.button == SDL_BUTTON_LEFT) {
      if (this->minimap.dragging) {
        this->minimap.dragging = false;
        minimap_handled = true;
      }
    }
  }

  // Forward event only if:
  // - minimap didn’t consume it
  // - not dragging sidebar
  // - not dragging terminal
  if (!minimap_handled &&
      !this->layout.dragging_sidebar &&
      !this->layout.dragging_terminal &&
      !this->layout.dragging_dock_divider) {

    if (this->layout.show_term && this->GetActiveTerminal()) {
      if (!this->GetActiveTerminal()->Event(event)) {
        if (this->GetEditor())
          this->GetEditor()->Event(event, this->res.pack);
      }
    } else {
      if (this->GetEditor())
        this->GetEditor()->Event(event, this->res.pack);
    }

    if (this->GetEditor()) {
      auto *ed = this->GetEditor();
      if (ed->close_requested) {
        ed->close_requested = false;
        CloseTab(*this, this->editor_controller.selected_editor);
      } else if (ed->split_requested == 1) {
        ed->split_requested = 0;
        auto *leaf = this->dock.FindNode(this->dock.active_leaf_id);
        if (leaf) leaf->editor_index = (int)this->editor_controller.selected_editor;
        this->dock.Split(this->dock.active_leaf_id, DockSplitDirection::HORIZONTAL);
      } else if (ed->split_requested == 2) {
        ed->split_requested = 0;
        auto *leaf = this->dock.FindNode(this->dock.active_leaf_id);
        if (leaf) leaf->editor_index = (int)this->editor_controller.selected_editor;
        this->dock.Split(this->dock.active_leaf_id, DockSplitDirection::VERTICAL);
      } else if (!ed->open_file_requested.empty()) {
        std::string path = ed->open_file_requested;
        ed->open_file_requested.clear();
        TryOpenFile(*this, path);
      }
    }

  }

  this->scale = Math::Clamp(this->scale, 0.25f, 10.0f);

  return SDL_APP_CONTINUE;
}








static void RenderFrame(Redactor &redactor, UiBuilder &ui)
{
  TTF_SetFontSize(redactor.res.pack.GetFont("font.ui"), redactor.scale*20);
  TTF_SetFontSize(redactor.res.pack.GetFont("font.code"), redactor.scale*20*redactor.font_scale);

  UiBuilderResult ui_result = ui.Leak();
  LayoutResult layout_result = Layout(&ui_result, &redactor.focus, redactor.scale);

  GfxBuilder gfx = GfxBuilder::Begin(&redactor.persistent_gfx_buffer);

  for (UZ i = 0; i < layout_result.count; i++) {
    LayoutResultObj *obj = &layout_result.results[i];

    if (obj->element->hash != 0) {
      redactor.focus.AddElement(obj->element->hash, obj->rect, obj->clip_rect);
    }

    AddCommandFromLayoutResult(&gfx, obj);

    if (obj->element->id.starts_with("editor_")) {
      uint64_t leaf_id = 0;
      { std::string id_str(obj->element->id.substr(7)); if (!id_str.empty()) leaf_id = std::stoull(id_str); }
      DockNode *leaf = redactor.dock.FindNode(leaf_id);
      if (leaf) leaf->computed_rect = obj->rect;
      // If unsplit (root is a leaf), follow selected_editor; otherwise -1 means empty/home
      int ei = (leaf && leaf->editor_index >= 0)
        ? leaf->editor_index
        : (leaf == redactor.dock.root.get() ? (int)redactor.editor_controller.selected_editor : -1);

      if (redactor.focus.IsFocused(obj->element->hash)) {
        redactor.dock.active_leaf_id = leaf_id;
        if (ei >= 0) redactor.editor_controller.selected_editor = ei;
      }

      Editor *editor = leaf ? redactor.editor_controller.GetEditorAt(ei) : nullptr;
      if (editor && !editor->is_home && !editor->is_settings) {
        editor->is_hovered = redactor.focus.IsHovered(obj->element->hash);
        editor->SetRect(obj->rect);
        editor->vim_mode = redactor.config.vim_mode;

        if (editor == redactor.GetEditor() && redactor.search_view.pending_nav) {
          redactor.search_view.pending_nav = false;
          int line0 = redactor.search_view.pending_line;
          int col   = redactor.search_view.pending_column;
          int qlen  = (int)redactor.search_view.pending_query.size();
          editor->cursor_a = {line0, col};
          editor->cursor_b = {line0, col + qlen};
          editor->CenterScrollToCursor();
          editor->Focus();
        }

        if (editor == redactor.GetEditor() && redactor.config.llm.enabled && !editor->is_diff) {
          Uint64 now_ticks = SDL_GetTicks();
          if (editor->ghost_pending && (now_ticks - editor->last_edit_time >= (Uint64)redactor.config.llm.debounce_ms)) {
            editor->ghost_pending = false;
            I32 start_line = std::max(0, editor->cursor_a.line - 100);
            I32 end_line = std::min((I32)editor->buffer.lines.size() - 1, editor->cursor_a.line + 50);

            std::string prefix = editor->buffer.GetRange({BufferCurs{start_line, 0}, editor->cursor_a});
            std::string suffix = editor->buffer.GetRange({editor->cursor_a, BufferCurs{end_line, editor->buffer.LineLength(end_line)}});

            editor->ghost_cursor = editor->cursor_a;
            editor->ghost_text.clear();
            editor->ghost_request_id = redactor.llm_service.RequestCompletion(prefix, suffix, editor->file_target.filename);
          }

          // Real-time streaming chunks
          LlmChunk chunk;
          while (redactor.llm_service.PollChunk(chunk)) {
            if (chunk.id == editor->ghost_request_id && chunk.success) {
              if (editor->cursor_a.line == editor->ghost_cursor.line && editor->cursor_a.column == editor->ghost_cursor.column) {
                editor->ghost_text += chunk.delta;
              }
            } else if (chunk.id == redactor.ai_edit.request_id && chunk.success) {
              redactor.ai_edit.proposed_code += chunk.delta;
              if (chunk.is_done) {
                redactor.ai_edit.is_generating = false;
                redactor.ai_edit.show_diff_preview = true;
              }
            }
          }

          LlmResponse llm_resp;
          while (redactor.llm_service.PollResponse(llm_resp)) {
            if (llm_resp.id == editor->ghost_request_id && llm_resp.success) {
              if (editor->cursor_a.line == editor->ghost_cursor.line && editor->cursor_a.column == editor->ghost_cursor.column) {
                editor->ghost_text = llm_resp.completion;
              }
            } else if (llm_resp.id == redactor.ai_edit.request_id) {
              redactor.ai_edit.is_generating = false;
              if (llm_resp.success) {
                redactor.ai_edit.proposed_code = llm_resp.completion;
                redactor.ai_edit.show_diff_preview = true;
              } else {
                redactor.error_view.Error("AI Edit Failed", llm_resp.error.empty() ? "Model returned no output" : llm_resp.error);
              }
            }
          }
        }

        // Sync DAP debugger state (breakpoints and execution pointer)
        if (editor == redactor.GetEditor() && editor->file_target.is_file && !editor->file_target.filename.empty()) {
          editor->breakpoints = redactor.dap.GetBreakpointLines(editor->file_target.filename);
          if (redactor.dap.state == DapSessionState::PAUSED && redactor.dap.stopped_file == editor->file_target.filename) {
            editor->execution_line = redactor.dap.stopped_line;
          } else {
            editor->execution_line = -1;
          }

          if (!editor->on_breakpoints_changed) {
            editor->on_breakpoints_changed = [&redactor](const std::string &file, const std::vector<int> &lines) {
              redactor.dap.breakpoints[file].clear();
              for (int l : lines) {
                redactor.dap.breakpoints[file].push_back({.line = l, .verified = true});
              }
              if (redactor.dap.client && redactor.dap.client->is_alive.load()) {
                redactor.dap.client->SetBreakpoints(file, lines);
              }
            };
          }
        }

        editor->Draw(gfx, redactor.res.pack);
      }
      if (redactor.layout.show_sidebar) {
        redactor.layout.sidebar_edge_x = obj->rect.x;
      }
    }
    if (redactor.GetEditor() && redactor.minimap.show && obj->element->id == "minimap") {
      redactor.minimap.rect = obj->rect;
      auto editor = redactor.GetEditor();
      F32 line_height = TTF_GetFontSize(redactor.res.pack.GetFont("font.code")) * 1.5f;
      F32 content_height = line_height * editor->buffer.lines.size();
      static std::vector<TextLine> empty_lines;
      const auto &segments = [&]() -> const std::vector<TextLine>& {
        if (!editor->is_diff && editor->extension && editor->ext_state) {
          DocumentInfo doc{editor->buffer, editor->cursor_a, editor->file_target.filename, {}, editor->hl};
          return editor->extension->GetHighlights(*editor->ext_state, doc);
        }
        if (editor->is_diff) return editor->diff_segments;
        return empty_lines;
      }();
      const auto *diffs = !editor->is_diff ? &editor->gutter_diffs : nullptr;
      DrawMinimap(gfx, obj->rect, editor->buffer, segments,
                  editor->view.scroll, content_height, editor->rect.h, editor->hl, diffs);
    }
    if (redactor.layout.show_term && obj->element->id == "term") {
      auto *term = redactor.GetActiveTerminal();
      if (term) {
        term->is_focused = redactor.focus.IsFocused(obj->element->hash);
        term->SetViewport(obj->rect, redactor.res.pack);
        term->Draw(redactor.res.pack, gfx);
      }
      redactor.layout.terminal_edge_y = obj->rect.y;
      redactor.layout.terminal_bottom_y = obj->rect.y + obj->rect.h;
      redactor.layout.terminal_left_x = obj->rect.x;
      redactor.layout.terminal_right_x = obj->rect.x + obj->rect.w;
    }
  }

  // Propagate leaf rects up to split nodes for divider hit-testing
  redactor.dock.PropagateRects();

  gfx.End();
  redactor.gfx.Render(&redactor.persistent_gfx_buffer, &redactor.res.pack);
  
  ui.Free();
  

  if (!redactor.screenshot_and_exit_path.empty()) {
    SDL_Surface *surface = SDL_RenderReadPixels(redactor.sdl_renderer, NULL);
    if (surface) {
      SDL_SaveBMP(surface, redactor.screenshot_and_exit_path.c_str());
      SDL_DestroySurface(surface);
    }
    redactor.quit = true;
    return;
  }

  SDL_RenderPresent(redactor.sdl_renderer);

}

static void ProcessCommands(Redactor &redactor)
{
  CmdBufRead read(redactor.cmd_buf);
  while (read.HasCmd()) {
    auto cmd = read.GetCmd();
    if (cmd == "editor:save") {
      auto tab_id = read.GetInt();
      auto filename = read.GetStr();
      redactor.editor_controller.SaveAs(tab_id, filename);
    } else {
      Doctor::LogError("Unknown command: %.*s", cmd.size(), cmd.data());
    }
  }

}

void Redactor::ApplyWorkspaceEdit(const LspWorkspaceEdit &ws_edit)
{
  for (const auto &[path, edits] : ws_edit.changes) {
    if (edits.empty()) continue;

    bool applied_to_open = false;
    for (size_t i = 0; i < this->editor_controller.editors.size(); i++) {
      auto *ed = this->editor_controller.editors[i].get();
      if (ed && ed->file_target.filename == path) {
        ed->ApplyTextEdits(edits);
        applied_to_open = true;
        break;
      }
    }

    if (!applied_to_open) {
      auto file_str = FS::ReadRawFileString(path);
      if (file_str.has_value()) {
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
        FS::WriteRawFile(path, {(U8*)new_content.data(), new_content.size()});
      }
    }
  }

  if (this->file_tree.has_value()) {
    this->file_tree->Refresh();
  }
}

auto Redactor::Frame() -> SDL_AppResult
{
  Doctor::ProfileScope _profile("Frame");
  this->job_pool.ProcessMainThreadCallbacks();
  this->dap.Update();
  FlushOpenFileQueue(*this);
  this->lsp_service->Update();
  
  static Uint64 last_poll_time = 0;
  Uint64 current_time = SDL_GetTicks();
  if (current_time - last_poll_time > 1000) {
    this->ext_host.PollForChanges();
    last_poll_time = current_time;
  }

  if (auto *ed = this->GetEditor()) {
    if (auto *lsp = ed->GetLSP()) {
      if (lsp->definition.has_value() && lsp->definition->available) {
        auto def = *lsp->definition;
        lsp->definition = std::nullopt;
        if (!def.path.empty()) {
          this->PushNavLocation();
          this->editor_controller.OpenPath(*this->lsp_service, this->hl, def.path);
          if (auto *new_ed = this->GetEditor()) {
            new_ed->cursor_a = { (int)def.line, (int)def.column };
            new_ed->cursor_b = new_ed->cursor_a;
            new_ed->CenterScrollToCursor();
          }
        }
      }
      if (lsp->declaration.has_value() && lsp->declaration->available) {
        auto def = *lsp->declaration;
        lsp->declaration = std::nullopt;
        if (!def.path.empty()) {
          this->PushNavLocation();
          this->editor_controller.OpenPath(*this->lsp_service, this->hl, def.path);
          if (auto *new_ed = this->GetEditor()) {
            new_ed->cursor_a = { (int)def.line, (int)def.column };
            new_ed->cursor_b = new_ed->cursor_a;
            new_ed->CenterScrollToCursor();
          }
        }
      }
      if (lsp->implementation.has_value() && lsp->implementation->available) {
        auto def = *lsp->implementation;
        lsp->implementation = std::nullopt;
        if (!def.path.empty()) {
          this->PushNavLocation();
          this->editor_controller.OpenPath(*this->lsp_service, this->hl, def.path);
          if (auto *new_ed = this->GetEditor()) {
            new_ed->cursor_a = { (int)def.line, (int)def.column };
            new_ed->cursor_b = new_ed->cursor_a;
            new_ed->CenterScrollToCursor();
          }
        }
      }
      if (lsp->type_definition.has_value() && lsp->type_definition->available) {
        auto def = *lsp->type_definition;
        lsp->type_definition = std::nullopt;
        if (!def.path.empty()) {
          this->PushNavLocation();
          this->editor_controller.OpenPath(*this->lsp_service, this->hl, def.path);
          if (auto *new_ed = this->GetEditor()) {
            new_ed->cursor_a = { (int)def.line, (int)def.column };
            new_ed->cursor_b = new_ed->cursor_a;
            new_ed->CenterScrollToCursor();
          }
        }
      }

      if (lsp->references_available) {
        lsp->references_available = false;
        auto refs = std::move(lsp->references);
        if (!refs.empty()) {
          this->search_view.results.clear();
          this->search_view.query = "References";
          for (const auto &ref : refs) {
            std::string line_snippet;
            if (ref.path == ed->file_target.filename) {
              if (ref.line >= 0 && ref.line < (I64)ed->buffer.lines.size()) {
                line_snippet = ed->buffer.lines[ref.line].data;
              }
            } else {
              auto f = FS::ReadRawFileString(ref.path);
              if (f.has_value()) {
                Buffer temp_buf;
                temp_buf.Insert({0, 0}, *f);
                if (ref.line >= 0 && ref.line < (I64)temp_buf.lines.size()) {
                  line_snippet = temp_buf.lines[ref.line].data;
                }
              }
            }
            SearchResult res;
            res.file = ref.path;
            res.line = (int)ref.line + 1;
            res.column = (int)ref.column;
            res.text = line_snippet;
            this->search_view.results.push_back(res);
          }
          this->search_view.selected_result = 0;
          this->sidebar_view = SidebarViewKind::SEARCH;
          this->layout.show_sidebar = true;
        }
      }

      if (lsp->code_actions_available) {
        lsp->code_actions_available = false;
        if (!lsp->code_actions.empty()) {
          this->lsp_code_actions.actions = std::move(lsp->code_actions);
          this->lsp_code_actions.selected = 0;
          this->lsp_code_actions.open = true;
        }
      }

      if (lsp->rename_result.has_value() && lsp->rename_result->available) {
        auto ws = *lsp->rename_result;
        lsp->rename_result = std::nullopt;
        this->ApplyWorkspaceEdit(ws);
      }

      if (lsp->formatting_available) {
        lsp->formatting_available = false;
        auto edits = std::move(lsp->formatting_edits);
        if (!edits.empty()) {
          ed->ApplyTextEdits(std::move(edits));
        }
      }
    }
  }

  if (this->claude_bridge.running) {
    ClaudeSelectionInfo sel = GetClaudeSelectionInfo(*this);
    if (sel.has_file) {
      this->claude_bridge.NotifySelectionChanged(sel.file, sel.start_line, sel.start_col,
                                                  sel.end_line, sel.end_col, sel.text);
    }
  }

  Uint64 now = SDL_GetTicks();
  if (now - this->last_autosave_time > 5000) {
    this->crash_recovery.SaveDirtyBuffers(this->editor_controller);
    this->last_autosave_time = now;
  }

  int window_w, window_h;
  SDL_GetWindowSize(this->sdl_window, &window_w, &window_h);

  TTF_SetFontSize(this->res.pack.GetFont("font.ui"), 20);
  TTF_SetFontSize(this->res.pack.GetFont("font.code"), 20);

  this->focus.Clear();

  UiBuilder ui = UiBuilder::BeginRoot(&this->focus, &this->res.pack, window_w/this->scale, window_h/this->scale);
    ui.BeginScreen();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetPadding(1, 1);
    ui.SetBorder(0x444444FF);
    ui.BeginColumn();
      ui.SetColor(this->hl.GetOr(this->hl.Map("ui.background"), {0x333333FF}).color);
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      
      PutTitleBar(*this, ui);

      ui.BeginRow();
        ui.SetColor(0x222222FF);
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        PutSidebar(*this, ui, this->sidebar_view);
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          PutEditorArea(*this, ui);
          PutTerminalArea(*this, ui);
          PutStatusBar(*this, ui);
        ui.End();
      ui.End();
    ui.End();

    PutCompletions(*this, ui);
    PutContextMenu(*this, ui);
    PutPopups(*this, ui);
    PutActionMenu(*this, ui);
    PutFileSwitcher(*this, ui);
    PutLspModals(*this, ui);
    PutAiEditModal(*this, ui);
    PutDebugToolbar(*this, ui);

    ui.End();
  ui.End();

  this->focus.clicked_element_hash = 0;
  RenderFrame(*this, ui);

  if (quit) {
    if (this->editor_controller.IsDirty()) {
      this->unsaved.exit = true;
      this->quit = false;
    } else {
      return SDL_APP_SUCCESS;
    }
  }

  if (this->GetEditor())
    this->GetEditor()->AckFocus();

  ProcessCommands(*this);

  return SDL_APP_CONTINUE;
}


auto Redactor::GetEditor() -> Editor*
{
  return this->editor_controller.GetEditor();
}

TerminalUI* Redactor::GetActiveTerminal()
{
  if (this->terminals.empty()) {
    return this->CreateTerminal();
  }
  if (this->active_terminal_idx >= this->terminals.size()) {
    this->active_terminal_idx = this->terminals.size() - 1;
  }
  this->terminal_ui = this->terminals[this->active_terminal_idx].get();
  return this->terminal_ui;
}

TerminalUI* Redactor::CreateTerminal()
{
  TermColorscheme term_colorscheme = {};
  auto term_colorscheme_result = this->config.GetTermColorscheme();
  if (std::holds_alternative<TermColorscheme>(term_colorscheme_result)) {
    term_colorscheme = std::get<TermColorscheme>(term_colorscheme_result);
  }
  auto term = std::make_unique<TerminalUI>(this->config.terminal_cmd, term_colorscheme);
  term->title = "Terminal " + std::to_string(this->terminals.size() + 1);
  this->terminals.push_back(std::move(term));
  this->active_terminal_idx = this->terminals.size() - 1;
  this->terminal_ui = this->terminals[this->active_terminal_idx].get();
  return this->terminal_ui;
}

void Redactor::CloseTerminal(size_t index)
{
  if (index >= this->terminals.size()) return;
  this->terminals.erase(this->terminals.begin() + index);
  if (this->terminals.empty()) {
    this->layout.show_term = false;
    this->terminal_ui = nullptr;
    this->active_terminal_idx = 0;
    if (this->GetEditor()) this->GetEditor()->is_focused = true;
  } else {
    if (this->active_terminal_idx >= this->terminals.size()) {
      this->active_terminal_idx = this->terminals.size() - 1;
    }
    this->terminal_ui = this->terminals[this->active_terminal_idx].get();
  }
}

void Redactor::PushNavLocation()
{
  auto *ed = this->GetEditor();
  if (!ed || ed->is_home || ed->is_settings || ed->file_target.filename.empty()) return;
  NavLocation loc {
    .path = ed->file_target.filename,
    .cursor = ed->cursor_a
  };
  if (!nav_back_stack.empty() && nav_back_stack.back().path == loc.path && 
      nav_back_stack.back().cursor.line == loc.cursor.line && 
      nav_back_stack.back().cursor.column == loc.cursor.column) {
    return;
  }
  nav_back_stack.push_back(loc);
  nav_forward_stack.clear();
}

void Redactor::NavigateBack()
{
  if (nav_back_stack.empty()) return;
  auto *cur_ed = this->GetEditor();
  if (cur_ed && !cur_ed->is_home && !cur_ed->is_settings && !cur_ed->file_target.filename.empty()) {
    nav_forward_stack.push_back({
      .path = cur_ed->file_target.filename,
      .cursor = cur_ed->cursor_a
    });
  }
  NavLocation target = nav_back_stack.back();
  nav_back_stack.pop_back();

  this->editor_controller.OpenPath(*this->lsp_service, this->hl, target.path);
  if (auto *ed = this->GetEditor()) {
    ed->cursor_a = target.cursor;
    ed->cursor_b = target.cursor;
    ed->CenterScrollToCursor();
  }
}

void Redactor::NavigateForward()
{
  if (nav_forward_stack.empty()) return;
  auto *cur_ed = this->GetEditor();
  if (cur_ed && !cur_ed->is_home && !cur_ed->is_settings && !cur_ed->file_target.filename.empty()) {
    nav_back_stack.push_back({
      .path = cur_ed->file_target.filename,
      .cursor = cur_ed->cursor_a
    });
  }
  NavLocation target = nav_forward_stack.back();
  nav_forward_stack.pop_back();

  this->editor_controller.OpenPath(*this->lsp_service, this->hl, target.path);
  if (auto *ed = this->GetEditor()) {
    ed->cursor_a = target.cursor;
    ed->cursor_b = target.cursor;
    ed->CenterScrollToCursor();
  }
}
