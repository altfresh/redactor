#include "Redactor.hpp"
#include "Basics/TempStringBuf.hpp"
#include "Redactor/ActionMenu.hpp"
#include "Redactor/ContextMenu.hpp"
#include "Redactor/Popup.hpp"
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
    redactor.unsaved_changes = true;
    redactor.unsaved_file_index = i;
  } else {
    redactor.editor_controller.CloseTab(i);
  }
}

static void UpdateSearchMatches(Redactor &redactor)
{
  redactor.search_matches.clear();
  redactor.search_match_index = 0;

  auto *editor = redactor.GetEditor();
  if (!editor || redactor.search_buf[0] == '\0') return;

  std::string_view query = redactor.search_buf;
  if (query.empty()) return;

  for (IZ l = 0; l < (IZ)editor->buffer.line_count; l++) {
    std::string_view line_text(editor->buffer.lines[l].data, editor->buffer.lines[l].size);
    size_t pos = 0;
    while ((pos = line_text.find(query, pos)) != std::string_view::npos) {
      BufferCurs from = { (int)l, (int)pos };
      BufferCurs to = { (int)l, (int)(pos + query.length()) };
      redactor.search_matches.push_back({ from, to });
      pos += query.length();
    }
  }

  if (!redactor.search_matches.empty()) {
    editor->cursor_b = redactor.search_matches[0].from;
    editor->cursor_a = redactor.search_matches[0].to;
  }
}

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
  std::string ext = FS::GetExtension(path);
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
          redactor.show_sidebar = true;
          redactor.sidebar_view = SidebarViewKind::FILE_TREE;
        } else if (IsDbFile(path)) {
          redactor.sqlite_view.db_path = path;
          redactor.sqlite_view.Connect(path);
          redactor.show_sidebar = true;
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
    gfx->AddRect(obj->element->color,        obj->rect);
    gfx->AddRect(obj->element->color_top,    {rect.x, rect.y, rect.w, 1});
    gfx->AddRect(obj->element->color_bottom, {rect.x, rect.y + rect.h - 1, rect.w, 1});
    gfx->AddRect(obj->element->color_left,   {rect.x, rect.y, 1, rect.h});
    gfx->AddRect(obj->element->color_right,  {rect.x + rect.w - 1, rect.y, 1, rect.h});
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

static void PutFileTree(Redactor &redactor, UiBuilder &ui, FileTree &tree, FileTree::Node &node)
{
  std::string name = node.path.filename().string();
  std::string path = node.path.string();

  bool is_dragged = (redactor.file_tree_is_dragging && redactor.file_tree_drag_path == path);
  bool is_drop_target = (redactor.file_tree_is_dragging && redactor.file_tree_drop_target == path);

  ui.BeginColumn();
  ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
  ui.BeginRow();
    ui.SetID(path);
    ui.SetPointerCursor();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(5, 2);
    ui.SetAlign(0.0f, 0.5f);

    if (redactor.context_menu_open && redactor.context_menu_target_hash == ui.current->hash) {
      redactor.context_menu_target_path = path;
    }

    if (is_drop_target) {
      ui.SetColor(0x2B4E7EFF); // Drop target highlight
    } else if (is_dragged) {
      ui.SetColor(0x555555AA);
    } else if (ui.IsHovered()) {
      ui.SetColor(0x444444FF);
    }

    if (ui.IsHovered() && redactor.file_tree_is_dragging && redactor.file_tree_drag_path != path) {
      if (node.is_directory) {
        redactor.file_tree_drop_target = path;
      } else {
        redactor.file_tree_drop_target = node.path.parent_path().string();
      }
    }

    const char *icon = node.is_open ? "img.icons.collapse" : "img.icons.expand";
    if (node.is_directory) {
      ui.MediaImage(icon, 16, 0xAAAAAAFF);
    }

    FileIconInfo file_icon = GetFileIcon(name, node.is_directory, node.is_open);
    ui.MediaImage(file_icon.icon_id, 16, file_icon.color);

    ui.BeginRow();
      ui.SetDims(ui.DimPx(6), ui.DimAuto());
    ui.End();

    if (ui.IsClicked()) {
      if (node.is_directory) {
        node.is_open = !node.is_open;
      } else {
        redactor.open_file_que.Send({(U8*)path.data(), path.size()});
      }
    }

    // Drag start detection
    if (ui.IsPressed() && !redactor.file_tree_is_dragging) {
      redactor.file_tree_is_dragging = true;
      redactor.file_tree_drag_path = path;
      redactor.file_tree_drop_target.clear();
    }

    if (node.is_directory) {
      ui.MediaText("font.ui", name, 0xFFFFFFFF);
    } else {
      ui.MediaText("font.ui", name, 0xBBBBBBFF);
    }
  ui.End();
  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(15, 0);
    if (node.is_open) {
      for (auto *child = tree.GetChild(node); child; child = tree.GetSibling(*child)) {
        PutFileTree(redactor, ui, tree, *child);
      }
    }
  ui.End();
  ui.End();
}

void MaximizeOrRestore(SDL_Window *window)
{
  if (SDL_GetWindowFlags(window)&SDL_WINDOW_MAXIMIZED) {
    SDL_RestoreWindow(window);
  } else {
    SDL_MaximizeWindow(window);
  }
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
    lsp_client = redactor.GetEditor() ? redactor.GetEditor()->GetLSP() : nullptr;
    // print lsp diagnostics
    if (!lsp_client || lsp_client->diagnostics.empty()) {
      ui.MediaText("font.ui", "No diagnostics available", 0xFFFFFFFF);
    } else {
      for (const auto & diag : lsp_client->diagnostics) {
        char diagnostic[1024];
        snprintf(diagnostic, sizeof(diagnostic), "(%zu-%zu): %s",
        diag.line_start + 1, diag.line_end + 1, diag.msg.c_str());
        ui.MediaText("font.ui", diagnostic, 0xFFFFFFFF);
      }
    }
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
        redactor.git_info = GitService::GetRepoInfo(repo_root);

        // Branch header and Stage All button
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(4, 4);
          ui.MediaText("font.ui", TempStringBuf::Fmt("Branch: %s", redactor.git_info.current_branch.c_str()), 0x88CCFFFF);
          ui.Spring(1);
          if (Button(ui, "Stage All")) {
            GitService::StageAll(repo_root);
            redactor.git_info = GitService::GetRepoInfo(repo_root);
          }
        ui.End();

        // Commit box
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(4, 4);
          ui.BeginRow();
            ui.SetID("git_commit_box");
            ui.SetDims(ui.DimProp(1), ui.DimPx(28));
            ui.SetBorder(0x444444FF);
            ui.SetColor(0x222222FF);
            ui.SetPadding(4, 4);
            if (redactor.git_commit_buf[0] != '\0') {
              ui.MediaText("font.ui", redactor.git_commit_buf, 0xFFFFFFFF);
            } else {
              ui.MediaText("font.ui", "Commit message...", 0x777777FF);
            }
            if (ui.IsClicked()) {
              redactor.git_commit_input_active = true;
            }
          ui.End();

          ui.BeginRow();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(0, 4);
            if (Button(ui, "Commit")) {
              if (redactor.git_commit_buf[0] != '\0') {
                GitService::Commit(repo_root, redactor.git_commit_buf);
                redactor.git_commit_buf[0] = '\0';
                redactor.git_commit_input_active = false;
                redactor.git_info = GitService::GetRepoInfo(repo_root);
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

        if (redactor.git_info.status_files.empty()) {
          ui.BeginRow();
            ui.SetPadding(4, 2);
            ui.MediaText("font.ui", "Working tree clean", 0x88FF88FF);
          ui.End();
        } else {
          for (auto &st : redactor.git_info.status_files) {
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
                redactor.git_info = GitService::GetRepoInfo(repo_root);
              }
              if (Button(ui, "Diff")) {
                std::string file_diff = GitService::GetFileDiff(repo_root, st.path, st.is_staged);
                if (!file_diff.empty()) {
                  try {
                    auto parsed = DiffParse(file_diff);
                    auto [buf, ds] = DiffVisualize(parsed);
                    auto diff_ed = std::make_unique<Editor>(*redactor.lsp_service, redactor.hl, redactor.res.pack);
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
        }

        // Recent commits list
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.SetPadding(0, 8);
          ui.MediaText("font.ui", "History:", 0xFFFFFFFF);
        ui.End();

        for (auto &c : redactor.git_info.recent_commits) {
          ui.BeginColumn();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(4, 2);
            ui.SetBorder(0, 0x444444FF, 0, 0);
            ui.BeginRow();
              ui.MediaText("font.ui", c.short_hash, 0xFFAA44FF);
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
        ui.MediaText("font.ui", "Type to search...", 0x888888FF);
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
  }
}


void PutSidebar(Redactor &redactor, UiBuilder &ui, SidebarViewKind view)
{
  if (!redactor.show_sidebar) {
    return;
  }

  ui.BeginColumn();
    ui.SetDims(ui.DimPx(redactor.sidebar_width), ui.DimProp(1));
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
  this->file_picker.path_input[0] = '\0';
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
            this->file_picker.path_input[0] = '\0';
          }
        }
        ui.InsertGap(8, 8);
        std::string dir_display = "Location: " + this->file_picker.current_dir;
        ui.MediaText("font.ui", dir_display, 0xCCCCCCFF);
      ui.End();

      ui.InsertGap(8, 8);

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetColor(0x111111FF);
        ui.SetBorder(0x444444FF);
        ui.SetPadding(6, 6);
        if (ui.IsHovered()) {
          SDL_SetCursor(this->cursor_text);
        }
        std::string filter_str = this->file_picker.path_input[0] ? this->file_picker.path_input : "Type path or filter...";
        ui.MediaText("font.ui", filter_str, this->file_picker.path_input[0] ? 0xFFFFFFFF : 0x888888FF);
      ui.End();

      ui.InsertGap(8, 8);

      ui.BeginColumn();
        ui.SetID("file_picker_list");
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        ui.SetColor(0x1A1A1AFF);
        ui.SetBorder(0x333333FF);
        ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
        ui.SetPadding(4, 4);

        std::vector<FS::Entry> entries;
        try {
          entries = FS::ListDir(this->file_picker.current_dir);
        } catch (...) {}

        std::string filter_q = this->file_picker.path_input;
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
                this->file_picker.path_input[0] = '\0';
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
        if (this->file_picker.path_input[0] != '\0') {
          std::string target_path = (std::filesystem::path(this->file_picker.current_dir) / this->file_picker.path_input).string();
          if (!FS::IsDir(target_path) && FS::IsDir(this->file_picker.path_input)) {
            target_path = this->file_picker.path_input;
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
  for (size_t i = 1; i < args.size(); i++) {
    std::string_view arg = args[i];
    if (arg == "--screenshot-and-exit" && i + 1 < args.size()) {
      this->screenshot_and_exit_path = args[i + 1];
      i++;
    }
  }

  this->shortcut_view.Register(Shortcut::Parse("ctrl+S"), "Save");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+O"), "Open");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+N"), "New");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+W"), "Close");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+A"), "Select All");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+C"), "Copy");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+X"), "Cut");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+V"), "Paste");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+Z"), "Undo");
  this->shortcut_view.Register(Shortcut::Parse("alt+UP"), "Move Line Up");
  this->shortcut_view.Register(Shortcut::Parse("alt+DOWN"), "Move Line Down");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+F"), "Search");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+M"), "Toggle Minimap");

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

  this->scale = this->config.ui_scale;
  this->font_scale = 1.0;
  this->ext_host.LoadDirectory("extensions");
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
  this->terminal_ui = new TerminalUI(this->config.terminal_cmd, term_colorscheme);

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
      i++;
    } else if (arg == "--open-home") {
      this->editor_controller.OpenHome(*this->lsp_service, this->hl);
    } else if (arg == "--open-settings") {
      this->editor_controller.OpenSettings(*this->lsp_service, this->hl);
    } else if (arg == "--open-sqlite" && i + 1 < args.size()) {
      std::string db_path = args[i + 1];
      this->sqlite_view.db_path = db_path;
      this->sqlite_view.Connect(db_path);
      this->show_sidebar = true;
      this->sidebar_view = SidebarViewKind::SQLITE;
      i++;
    } else {
      std::string path(arg);
      if (FS::IsDir(path)) {
        Doctor::LogInfo("Root dir: %s\n", path.c_str());
        this->file_tree = FileTree(path);
        this->crash_recovery.Init(path);
        this->editor_controller.crash_recovery = &this->crash_recovery;
        this->show_sidebar = true;
        this->sidebar_view = SidebarViewKind::FILE_TREE;
      } else {
        Doctor::LogInfo("File: %s\n", path.c_str());
        this->open_file_que.Send({(U8*)path.data(), path.size()});
      }
    }
  }
}

Redactor::~Redactor()
{
  open_file_que.Del();
  delete lsp_service;

  SDL_DestroyCursor(cursor_default);
  SDL_DestroyCursor(cursor_ew_resize);
  SDL_DestroyCursor(cursor_ns_resize);
  SDL_DestroyCursor(cursor_text);
  SDL_DestroyCursor(cursor_pointer);

  SDL_DestroyRenderer(sdl_renderer);
  SDL_DestroyWindow(sdl_window);
}

auto Redactor::Event(SDL_Event &event) -> SDL_AppResult
{
  if (event.type == SDL_EVENT_QUIT) {
    if (this->editor_controller.IsDirty()) {
      this->unsaved_changes_exit = true;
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
    if (this->dragging_sidebar) {
      int window_w, window_h;
      SDL_GetWindowSize(this->sdl_window, &window_w, &window_h);
      F32 new_width = mx / this->scale;
      F32 max_width = (window_w / this->scale) * MAX_FRACTION;
      F32 min_width = (window_w / this->scale) * MIN_FRACTION;
      if (new_width < min_width * 0.5f) {
        // Dragged below half of minimum -> will hide on release
        this->sidebar_width = min_width * 0.5f;
      } else {
        this->sidebar_width = Math::Clamp(new_width, min_width, max_width);
      }
      SDL_SetCursor(this->cursor_ew_resize);
    } else if (this->dragging_terminal) {
      int window_w, window_h;
      SDL_GetWindowSize(this->sdl_window, &window_w, &window_h);
      F32 new_height = (window_h - my) / this->scale;
      F32 max_height = (window_h / this->scale) * MAX_FRACTION;
      F32 min_height = (window_h / this->scale) * MIN_FRACTION;
      if (new_height < min_height * 0.5f) {
        this->terminal_height = min_height * 0.5f;
      } else {
        this->terminal_height = Math::Clamp(new_height, min_height, max_height);
      }
      SDL_SetCursor(this->cursor_ns_resize);
    } else {
      // Check hover over drag zones for cursor
      bool on_sidebar_edge = this->show_sidebar
        && mx >= this->sidebar_edge_x - DRAG_ZONE
        && mx <= this->sidebar_edge_x + DRAG_ZONE;
      bool on_terminal_edge = this->show_term
        && my >= this->terminal_edge_y - DRAG_ZONE
        && my <= this->terminal_edge_y + DRAG_ZONE
        && mx >= this->terminal_left_x
        && mx <= this->terminal_right_x;

      auto *editor = this->GetEditor();
      bool on_minimap = editor && this->show_minimap && this->minimap_rect.w > 0
        && mx >= this->minimap_rect.x && mx <= this->minimap_rect.x + this->minimap_rect.w
        && my >= this->minimap_rect.y && my <= this->minimap_rect.y + this->minimap_rect.h;
      bool on_editor = editor
        && mx >= editor->rect.x && mx <= editor->rect.x + editor->rect.w
        && my >= editor->rect.y && my <= editor->rect.y + editor->rect.h
        && !on_minimap;
      bool on_terminal = this->show_term
        && mx >= this->terminal_left_x && mx <= this->terminal_right_x
        && my >= this->terminal_edge_y && my <= this->terminal_bottom_y;

      bool wants_pointer = false;
      if (this->focus.hovered_element_hash != 0) {
        FocusElement *hovered = this->focus.Get(this->focus.hovered_element_hash);
        if (hovered && hovered->pointer_cursor) {
          wants_pointer = true;
        }
      }

      if (wants_pointer || (this->action_menu_open && this->action_menu_hovered)) {
        SDL_SetCursor(this->cursor_pointer);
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
    this->git_commit_input_active = false;
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
    F32 mx = event.button.x;
    F32 my = event.button.y;

    bool on_sidebar_edge = this->show_sidebar
      && mx >= this->sidebar_edge_x - DRAG_ZONE
      && mx <= this->sidebar_edge_x + DRAG_ZONE;
    bool on_terminal_edge = this->show_term
      && my >= this->terminal_edge_y - DRAG_ZONE
      && my <= this->terminal_edge_y + DRAG_ZONE
      && mx >= this->terminal_left_x
      && mx <= this->terminal_right_x;

    if (on_sidebar_edge) {
      this->dragging_sidebar = true;
    } else if (on_terminal_edge) {
      this->dragging_terminal = true;
    } else {
      this->focus.EventMouseDown();
    }
  }

  if (event.type == SDL_EVENT_DROP_FILE) {
    if (event.drop.data) {
      OpenFile(*this, event.drop.data);
    }
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
    if (this->dragging_sidebar) {
      int window_w, window_h;
      SDL_GetWindowSize(this->sdl_window, &window_w, &window_h);
      F32 min_width = (window_w / this->scale) * MIN_FRACTION;
      if (this->sidebar_width < min_width) {
        this->show_sidebar = false;
        this->sidebar_width = 400;
      }
      this->dragging_sidebar = false;
      SDL_SetCursor(this->cursor_default);
    } else if (this->dragging_terminal) {
      int window_w, window_h;
      SDL_GetWindowSize(this->sdl_window, &window_w, &window_h);
      F32 min_height = (window_h / this->scale) * MIN_FRACTION;
      if (this->terminal_height < min_height) {
        this->show_term = false;
        this->terminal_height = 300;
        this->terminal_ui->is_focused = false;
        if (this->GetEditor()) {
          this->GetEditor()->is_focused = true;
        }
      }
      this->dragging_terminal = false;
      SDL_SetCursor(this->cursor_default);
    } else {
      this->focus.EventMouseUp();
    }

    if (this->file_tree_is_dragging) {
      if (!this->file_tree_drag_path.empty() && !this->file_tree_drop_target.empty() && this->file_tree.has_value()) {
        this->file_tree->MovePath(this->file_tree_drag_path, this->file_tree_drop_target);
      }
      this->file_tree_is_dragging = false;
      this->file_tree_drag_path.clear();
      this->file_tree_drop_target.clear();
    }
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
    this->context_menu_open = false;
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_RIGHT) {
    this->context_menu_open = true;
    this->context_menu_pos = Vector2f{event.button.x, event.button.y};
    this->context_menu_target_hash = this->focus.GetImmediateHoverHash({event.button.x / this->scale, event.button.y / this->scale});
    this->context_menu_target_path.clear();
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_EQUALS && event.key.mod & SDL_KMOD_CTRL) {
    this->scale += 0.1;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_MINUS && event.key.mod & SDL_KMOD_CTRL) {
    this->scale -= 0.1;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_S && event.key.mod & SDL_KMOD_CTRL) {
    SaveFile(*this);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_N && event.key.mod & SDL_KMOD_CTRL) {
    OpenFile(*this, "");
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_O && event.key.mod & SDL_KMOD_CTRL) {
    this->OpenFileDialog();
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_W && event.key.mod & SDL_KMOD_CTRL) {
    CloseTab(*this, this->editor_controller.selected_editor);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_Q && event.key.mod & SDL_KMOD_CTRL) {
    if (this->editor_controller.IsDirty()) {
      this->unsaved_changes_exit = true;
    } else {
      return SDL_APP_SUCCESS;
    }
  }

  if (this->action_menu_open) {
    if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->action_menu_search);
      if (len + strlen(event.text.text) < sizeof(this->action_menu_search)) {
        strcat(this->action_menu_search, event.text.text);
        this->action_menu_selected = 0;
      }
      return SDL_APP_CONTINUE;
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->action_menu_open = false;
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_DOWN) {
        if (this->action_menu_selected + 1 < this->action_menu_item_count) {
          this->action_menu_selected++;
        }
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_UP) {
        if (this->action_menu_selected > 0) {
          this->action_menu_selected--;
        }
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->action_menu_search);
        if (len > 0) {
          this->action_menu_search[len - 1] = '\0';
          this->action_menu_selected = 0;
        }
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        this->action_menu_execute = true;
        return SDL_APP_CONTINUE;
      }
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_P && event.key.mod & SDL_KMOD_CTRL) {
    this->action_menu_open = !this->action_menu_open;
    if (this->action_menu_open) {
      this->action_menu_selected = 0;
      this->action_menu_execute = false;
      this->action_menu_search[0] = '\0';
    }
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
    this->show_minimap = !this->show_minimap;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_Z && event.key.mod & SDL_KMOD_ALT) {
    auto *editor = this->GetEditor();
    if (editor) {
      editor->word_wrap = !editor->word_wrap;
      if (editor->word_wrap) {
        editor->target_scroll_x = 0;
        editor->view.scroll_x = 0;
      }
    }
  }

  if (this->file_rename_popup_open) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_rename_popup_open = false;
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->file_rename_input[0] != '\0') {
          std::string dir = std::filesystem::path(this->file_rename_target).parent_path().string();
          std::string new_path = dir + "/" + this->file_rename_input;
          std::error_code ec;
          std::filesystem::rename(this->file_rename_target, new_path, ec);
          if (this->file_tree.has_value()) this->file_tree->Refresh();
        }
        this->file_rename_popup_open = false;
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->file_rename_input);
        if (len > 0) this->file_rename_input[len - 1] = '\0';
        return SDL_APP_CONTINUE;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->file_rename_input);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->file_rename_input) - 1) {
        strcat(this->file_rename_input, event.text.text);
      }
      return SDL_APP_CONTINUE;
    }
  }

  if (this->file_create_popup_open) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_create_popup_open = false;
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->file_create_input[0] != '\0') {
          std::string new_path = this->file_create_target_dir + "/" + this->file_create_input;
          FS::WriteRawFile(new_path, {});
          OpenFile(*this, new_path);
          if (this->file_tree.has_value()) this->file_tree->Refresh();
        }
        this->file_create_popup_open = false;
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->file_create_input);
        if (len > 0) this->file_create_input[len - 1] = '\0';
        return SDL_APP_CONTINUE;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->file_create_input);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->file_create_input) - 1) {
        strcat(this->file_create_input, event.text.text);
      }
      return SDL_APP_CONTINUE;
    }
  }

  if (this->file_picker.mode != FilePickerMode::NONE) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_picker.mode = FilePickerMode::NONE;
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->file_picker.path_input[0] != '\0') {
          std::string typed = this->file_picker.path_input;
          std::filesystem::path p = std::filesystem::path(this->file_picker.current_dir) / typed;
          if (FS::IsDir(p.string())) {
            this->file_picker.current_dir = p.string();
            this->file_picker.path_input[0] = '\0';
          } else if (FS::IsDir(typed)) {
            this->file_picker.current_dir = typed;
            this->file_picker.path_input[0] = '\0';
          } else {
            OpenFile(*this, p.string());
            this->file_picker.mode = FilePickerMode::NONE;
          }
        } else if (this->file_picker.mode == FilePickerMode::OPEN_FOLDER) {
          OpenFile(*this, this->file_picker.current_dir);
          this->file_picker.mode = FilePickerMode::NONE;
        }
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->file_picker.path_input);
        if (len > 0) {
          this->file_picker.path_input[len - 1] = '\0';
        }
        return SDL_APP_CONTINUE;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->file_picker.path_input);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->file_picker.path_input) - 1) {
        strcat(this->file_picker.path_input, event.text.text);
      }
      return SDL_APP_CONTINUE;
    }
  }

  if (this->show_search) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->show_search = false;
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->search_matches.empty()) {
          if (event.key.mod & SDL_KMOD_SHIFT) {
            if (this->search_match_index == 0) {
              this->search_match_index = this->search_matches.size() - 1;
            } else {
              this->search_match_index--;
            }
          } else {
            this->search_match_index = (this->search_match_index + 1) % this->search_matches.size();
          }
          auto *editor = this->GetEditor();
          if (editor) {
            auto m = this->search_matches[this->search_match_index];
            editor->cursor_b = m.from;
            editor->cursor_a = m.to;
          }
        }
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->search_buf);
        if (len > 0) {
          this->search_buf[len - 1] = '\0';
          UpdateSearchMatches(*this);
        }
        return SDL_APP_CONTINUE;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->search_buf);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->search_buf) - 1) {
        strcat(this->search_buf, event.text.text);
        UpdateSearchMatches(*this);
      }
      return SDL_APP_CONTINUE;
    }
  }

  if (this->git_commit_input_active) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->git_commit_input_active = false;
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_BACKSPACE) {
        size_t len = strlen(this->git_commit_buf);
        if (len > 0) {
          this->git_commit_buf[len - 1] = '\0';
        }
        return SDL_APP_CONTINUE;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->git_commit_buf[0] != '\0' && !this->git_info.repo_root.empty()) {
          GitService::Commit(this->git_info.repo_root, this->git_commit_buf);
          this->git_commit_buf[0] = '\0';
          this->git_commit_input_active = false;
          this->git_info = GitService::GetRepoInfo(this->git_info.repo_root);
        }
        return SDL_APP_CONTINUE;
      }
    } else if (event.type == SDL_EVENT_TEXT_INPUT) {
      size_t len = strlen(this->git_commit_buf);
      size_t add_len = strlen(event.text.text);
      if (len + add_len < sizeof(this->git_commit_buf) - 1) {
        strcat(this->git_commit_buf, event.text.text);
      }
      return SDL_APP_CONTINUE;
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F && (event.key.mod & SDL_KMOD_CTRL) && (event.key.mod & SDL_KMOD_SHIFT)) {
    this->show_sidebar = true;
    this->sidebar_view = SidebarViewKind::SEARCH;
    this->search_view.input_focused = true;
    this->search_view.path_focused = false;
    if (this->search_view.path.empty() && this->file_tree.has_value() && this->file_tree->GetRoot()) {
      this->search_view.path = this->file_tree->GetRoot()->path.string();
    }
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F && (event.key.mod & SDL_KMOD_CTRL) && !(event.key.mod & SDL_KMOD_SHIFT)) {
    this->show_search = !this->show_search;
    if (this->show_search) {
      this->search_buf[0] = '\0';
      this->search_matches.clear();
      this->search_match_index = 0;
    }
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_Z && event.key.mod & SDL_KMOD_CTRL) {
    if (this->GetEditor()) this->GetEditor()->Undo();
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
          Buffer *buf = nullptr;
          if (this->GetEditor()) {
            buf = &this->GetEditor()->buffer;
          }
          this->search_view.Execute(buf);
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

  // Minimap click/drag handling
  bool minimap_handled = false;

  if (this->GetEditor() && this->show_minimap && this->minimap_rect.w > 0) {
    auto editor = this->GetEditor();

    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
        event.button.button == SDL_BUTTON_LEFT) {
      SDL_FPoint mp = {event.button.x, event.button.y};

      if (SDL_PointInRectFloat(&mp, &this->minimap_rect)) {
        this->minimap_dragging = true;

        F32 line_height =
          TTF_GetFontSize(this->res.pack.GetFont("font.code")) * 1.5f;
        F32 content_height =
          line_height * editor->buffer.line_count;

        editor->target_scroll = MinimapMapClick(
          this->minimap_rect,
          event.button.y,
          editor->buffer,
          content_height,
          editor->rect.h
        );

        minimap_handled = true;
      }
    }

    if (event.type == SDL_EVENT_MOUSE_MOTION && this->minimap_dragging) {
      F32 line_height =
        TTF_GetFontSize(this->res.pack.GetFont("font.code")) * 1.5f;
      F32 content_height =
        line_height * editor->buffer.line_count;

      editor->target_scroll = MinimapMapClick(
        this->minimap_rect,
        event.motion.y,
        editor->buffer,
        content_height,
        editor->rect.h
      );

      minimap_handled = true;
    }

    if (event.type == SDL_EVENT_MOUSE_BUTTON_UP &&
        event.button.button == SDL_BUTTON_LEFT) {
      if (this->minimap_dragging) {
        this->minimap_dragging = false;
        minimap_handled = true;
      }
    }
  }

  // Forward event only if:
  // - minimap didn’t consume it
  // - not dragging sidebar
  // - not dragging terminal
  if (!minimap_handled &&
      !this->dragging_sidebar &&
      !this->dragging_terminal) {

    if (this->show_term) {
      if (!this->terminal_ui->Event(event)) {
        if (this->GetEditor())
          this->GetEditor()->Event(event, this->res.pack);
      }
    } else {
      if (this->GetEditor())
        this->GetEditor()->Event(event, this->res.pack);
    }
  }

  this->scale = Math::Clamp(this->scale, 0.25f, 10.0f);

  return SDL_APP_CONTINUE;
}

static void PutTitleBar(Redactor &redactor, UiBuilder &ui)
{
      ui.BeginRow();
        ui.SetID("titlebar");
        // HACK!!
        redactor.titlebar_hash = ui.current->hash;
        Rgba border_c = redactor.hl.GetOr(redactor.hl.Map("editor.gutter.border"), {0x444444FF}).color;
        ui.SetBorder(0, border_c, 0, 0);
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetAlign(0.0f, 0.5f);
        ui.BeginRow();
          ui.SetPadding(0, 0);
          ui.BeginRow();
            ui.SetPadding(10, 0);
            ui.SetAlign(0.0f, 0.5f);
            ui.BeginRow();
              ui.SetPadding(5, 5);
              ui.MediaImage("img.logo", 24);
            ui.End();
          ui.End();
        ui.End();

        if (PutIconButton(ui, "img.icons.open_empty", 21, "new_empty")) {
          OpenEmptyFile(redactor);
        }
        if (PutIconButton(ui, "img.icons.open_file", 21, "open_file")) {
          redactor.OpenFileDialog();
        }
        if (PutIconButton(ui, "img.icons.open_dir", 21, "open_dir")) {
          OpenFolderDialog(redactor);
        }

        IZ tab_closed=-1;
        {
          TabView tab_view{ui, &redactor.hl};

          IZ i=0;
          for (auto &editor : redactor.editor_controller.editors) {
            std::string title = "<scratch>";
            FileIconInfo icon_info = {"img.icons.open_empty", 0xAAAAAAFF};
            if (editor->is_home) {
              title = "Home";
              icon_info = {"img.logo", 0xFFFFFFFF};
            } else if (editor->is_settings) {
              title = "Settings";
              icon_info = {"img.icons.info", 0xFFFFFFFF};
            } else if (editor->file_target.is_file) {
              title = FS::GetFileName(editor->file_target.filename);
              icon_info = GetFileIcon(title, false, false);
            }
            if (editor->is_dirty) {
              title += "*";
            }

            switch (tab_view.Put(title, i==redactor.editor_controller.selected_editor, icon_info.icon_id, icon_info.color)) {
              case TabView::Action::SELECT:
                redactor.editor_controller.selected_editor = i;
                break;
              case TabView::Action::CLOSE:
                tab_closed=i;
                break;
              default:
                break;
            }
            i++;
          }
        }

        if (tab_closed != -1) {
          CloseTab(redactor, tab_closed);
        }

        const char *SIDEBAR_ICON = redactor.show_sidebar
          ? "img.icons.sidebar.on"
          : "img.icons.sidebar.off";
        if (PutIconButton(ui, SIDEBAR_ICON, 21, "sidebar")) {
          redactor.show_sidebar = !redactor.show_sidebar;
        }
        if (PutIconButton(ui, "img.icons.term", 21, "termbtn")) {
          redactor.show_term = !redactor.show_term;
          redactor.terminal_ui->is_focused = redactor.show_term;
          if (redactor.GetEditor()) {
            redactor.GetEditor()->is_focused = !redactor.show_term;
          }
        }

        ui.BeginRow();
          ui.SetPadding(10, 10);
        ui.End();
        if (PutIconButton(ui, "img.icons.minimize", 21, "minimize")) {
          SDL_MinimizeWindow(redactor.sdl_window);
        }
        if (PutIconButton(ui, "img.icons.maximize", 21, "maximize")) {
          MaximizeOrRestore(redactor.sdl_window);
        }
        if (PutIconButton(ui, "img.icons.close", 21, "close")) {
          redactor.quit = true;
        }
      ui.End();
}

static void PutEditorArea(Redactor &redactor, UiBuilder &ui)
{
          ui.BeginScreen();
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
              ui.BeginRow();
                ui.SetID("editor");
                ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
                ui.SetColor(redactor.hl.GetOr(redactor.hl.Map("editor.background"), {0x222222FF}).color);
                ui.SetBorder(0, 0, 0, 0x444444FF);
                if (!redactor.GetEditor() || redactor.GetEditor()->is_home) {
                  redactor.home_view.Draw(redactor, ui);
                } else if (redactor.GetEditor()->is_settings) {
                  redactor.settings_view.Draw(redactor, ui);
                }
              ui.End();
              if (redactor.GetEditor() && !redactor.GetEditor()->is_home && !redactor.GetEditor()->is_settings && redactor.show_minimap) {
                ui.BeginColumn();
                  ui.SetID("minimap");
                  ui.SetDims(ui.DimPx(80), ui.DimProp(1.0f));
                  ui.SetColor(redactor.hl.GetOr(redactor.hl.Map("editor.background"), {0x222222FF}).color);
                ui.End();
              }
            ui.End();
            if (redactor.GetEditor() && !redactor.GetEditor()->is_home && !redactor.GetEditor()->is_settings) {
              ui.BeginRow();
                ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
                ui.SetPadding(10, 10);
                ui.SetAlign(1.0f, 1.0f);
                ui.BeginRow();
                  ui.SetColor(0x333333FF);
                  ui.SetBorder(0x444444FF);
                  if (redactor.GetEditor()->is_table) {
                    if (Button(ui, "Table View")) {
                      redactor.GetEditor()->ToggleTableView(redactor.res.pack);
                    }
                  }
                  if (PutIconButton(ui, "img.icons.expand", 21, "expand")) {
                    redactor.font_scale += 0.1;
                  }
                  if (PutIconButton(ui, "img.icons.collapse", 21, "collapse")) {
                    redactor.font_scale -= 0.1;
                  }
                  redactor.font_scale = Math::Clamp(redactor.font_scale, 0.25f, 4.0f);
                ui.End();
              ui.End();
            }
          ui.End();

}

static void PutTerminalArea(Redactor &redactor, UiBuilder &ui)
{
          if (redactor.show_term) {
            ui.BeginRow();
              ui.SetPadding(10, 10);
              ui.SetBorder(0x444444FF, 0, 0, 0);
              ui.SetDims(ui.DimProp(1.0f), ui.DimPx(redactor.terminal_height));
              ui.BeginRow();
                ui.SetID("term");
                ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
              ui.End();
            ui.End();
          }
}

static void PutStatusBar(Redactor &redactor, UiBuilder &ui)
{
          if (redactor.GetEditor() && !redactor.GetEditor()->is_home && !redactor.GetEditor()->is_settings) {
            auto *editor = redactor.GetEditor();
            StatusBar status_bar(ui);

            // Dirty status
            if (editor->is_dirty) {
              status_bar.Add("● Unsaved");
            } else {
              status_bar.Add("Saved");
            }

            // Line Endings
            switch (editor->doc_info.line_ending) {
            case DocLineEndings::CR: status_bar.Add("CR"); break;
            case DocLineEndings::CRLF: status_bar.Add("CRLF"); break;
            case DocLineEndings::LF: status_bar.Add("LF"); break;
            case DocLineEndings::UNKNOWN: status_bar.Add("UNK"); break;
            }

            // Indentation
            switch (editor->doc_info.indent_style) {
            case DocIndentStyle::TABS:
              status_bar.Add("Tabs");
              break;
            case DocIndentStyle::SPACES:
              status_bar.Add(TempStringBuf::Fmt("Spaces: %u", editor->doc_info.indent_size));
              break;
            case DocIndentStyle::UNKNOWN:
              status_bar.Add("Unknown Indent");
              break;
            }

            // Cursor & Selection Info
            char sel_buf[64] = "";
            if (editor->cursor_a.line != editor->cursor_b.line || editor->cursor_a.column != editor->cursor_b.column) {
              BufferRange range = editor->buffer.NormalizeRange({editor->cursor_b, editor->cursor_a});
              if (range.from.line == range.to.line) {
                snprintf(sel_buf, sizeof(sel_buf), " (%d sel)", range.to.column - range.from.column);
              } else {
                snprintf(sel_buf, sizeof(sel_buf), " (%d lines sel)", range.to.line - range.from.line + 1);
              }
            }

            status_bar.Add(TempStringBuf::Fmt("Ln %u/%u, Col %u%s",
              (unsigned)(editor->cursor_a.line + 1),
              (unsigned)editor->buffer.line_count,
              (unsigned)(editor->cursor_a.column + 1),
              sel_buf));
          }
}

static void PutCompletions(Redactor &redactor, UiBuilder &ui)
{
    if (redactor.GetEditor()) {
      auto completions = redactor.GetEditor()->GetCompletions();
      if (completions.size() > 0) {
        Rect cursor_rect = redactor.GetEditor()->GetCursorRect(redactor.res.pack);
        int selected = redactor.GetEditor()->completion_selected;
        ui.BeginScreen();
          ui.SetDims(ui.DimProp(1), ui.DimProp(1));
          ui.SetPadding(cursor_rect.x / redactor.scale, (cursor_rect.y + cursor_rect.h) / redactor.scale);
          ui.BeginColumn();
            ui.SetOverflow(UiOverflow::CLIP, UiOverflow::CLIP);
            ui.SetBorder(0x444444FF);
            ui.SetColor(0x222222FF);
            int i = 0;
            for (auto &completion : completions) {
              ui.BeginRow();
                ui.SetPadding(4, 2);
                if (i == selected) {
                  ui.SetColor(0x444488FF);
                }
                ui.BeginRow();
                  ui.MediaText("font.code", completion, 0xFFFFFFFF);
                ui.End();
              ui.End();
              i++;
            }
          ui.End();
        ui.End();
      }
    }

}

static void PutContextMenu(Redactor &redactor, UiBuilder &ui)
{
    if (redactor.context_menu_open) {
      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetPadding(redactor.context_menu_pos.x/redactor.scale, redactor.context_menu_pos.y/redactor.scale);
        {
          ContextMenu context_menu(ui);
          if (!redactor.context_menu_target_path.empty()) {
            bool is_root = false;
            if (redactor.file_tree.has_value() && redactor.file_tree->GetRoot()) {
              if (redactor.context_menu_target_path == redactor.file_tree->GetRoot()->path.string()) {
                is_root = true;
              }
            }

            if (!is_root) {
              if (context_menu.AddButton("Copy")) {
                redactor.clipboard_file_path = redactor.context_menu_target_path;
              }
            }
            if (!redactor.clipboard_file_path.empty()) {
              if (context_menu.AddButton("Paste")) {
                std::string target_dir = redactor.context_menu_target_path;
                if (!FS::IsDir(target_dir)) {
                  target_dir = std::filesystem::path(target_dir).parent_path().string();
                }
                std::string filename = FS::GetFileName(redactor.clipboard_file_path);
                std::string dest = target_dir + "/" + filename;
                if (!std::filesystem::exists(dest)) {
                  std::error_code ec;
                  std::filesystem::copy(redactor.clipboard_file_path, dest, ec);
                  if (redactor.file_tree.has_value()) {
                    redactor.file_tree->Refresh();
                  }
                }
              }
            }
            if (!is_root) {
              if (context_menu.AddButton("Rename")) {
                redactor.file_rename_popup_open = true;
                redactor.file_rename_target = redactor.context_menu_target_path;
                snprintf(redactor.file_rename_input, sizeof(redactor.file_rename_input), "%s", FS::GetFileName(redactor.file_rename_target).c_str());
              }
              if (context_menu.AddButton("Remove")) {
                redactor.file_remove_confirm_open = true;
                redactor.file_remove_target = redactor.context_menu_target_path;
              }
            }
            if (context_menu.AddButton("Create File")) {
              redactor.file_create_popup_open = true;
              std::string target_dir = redactor.context_menu_target_path;
              if (!FS::IsDir(target_dir)) {
                target_dir = std::filesystem::path(target_dir).parent_path().string();
              }
              redactor.file_create_target_dir = target_dir;
              redactor.file_create_input[0] = '\0';
            }
          } else if (redactor.GetEditor()) {
            if (context_menu.AddButton("Save")) {
              SaveFile(redactor);
            }
            if (context_menu.AddButton("Save As")) {
              SaveFileDialog(redactor);
            }
            if (context_menu.AddButton("Close")) {
              CloseTab(redactor, redactor.editor_controller.selected_editor);
            }
          }
        }
      ui.End();
    }

}

static void PutPopups(Redactor &redactor, UiBuilder &ui)
{
    if (redactor.unsaved_changes) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Unsaved changes",
        .msg = "Are you sure you want to close without saving?",
        .options = {"Yes", "No"},
      }.Display(ui, redactor.res.pack)) {
      case 0: {
        if (redactor.unsaved_file_index >= 0 && redactor.unsaved_file_index < redactor.editor_controller.editors.size()) {
          auto &ed = redactor.editor_controller.editors[redactor.unsaved_file_index];
          redactor.crash_recovery.ClearBuffer(ed->file_target.filename);
        }
        redactor.editor_controller.CloseTab(redactor.unsaved_file_index);
        redactor.unsaved_file_index=0;
        redactor.unsaved_changes = false;
        break;
      }
      case 1:
        redactor.unsaved_file_index=0;
        redactor.unsaved_changes = false;
        break;
      }
    }

    if (redactor.unsaved_changes_exit) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Unsaved changes",
        .msg = "Are you sure you want to exit without saving?",
        .options = {"Yes", "No"},
      }.Display(ui, redactor.res.pack)) {
      case 0:
        for (auto &ed : redactor.editor_controller.editors) {
          if (ed->is_dirty) {
            redactor.crash_recovery.ClearBuffer(ed->file_target.filename);
          }
        }
        redactor.editor_controller = {};
        redactor.quit = true;
        redactor.unsaved_changes_exit = false;
        break;
      case 1:
        redactor.quit = false;
        redactor.unsaved_changes_exit = false;
        break;
      }
    }

    if (redactor.error_view.errors.size()) {
      ErrorPopup &first = redactor.error_view.errors[0];
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = first.title,
        .msg = first.msg,
        .options = {"OK"},
      }.Display(ui, redactor.res.pack)) {
      case 0:
        redactor.error_view.errors.erase(redactor.error_view.errors.begin());
        break;
      }
    }

    if (redactor.file_remove_confirm_open) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Delete File",
        .msg = "Are you sure you want to delete " + FS::GetFileName(redactor.file_remove_target) + "?",
        .options = {"Yes", "No"},
      }.Display(ui, redactor.res.pack)) {
      case 0:
        {
          std::error_code ec;
          std::filesystem::remove_all(redactor.file_remove_target, ec);
          if (redactor.file_tree.has_value()) redactor.file_tree->Refresh();
          redactor.file_remove_confirm_open = false;
        }
        break;
      case 1:
        redactor.file_remove_confirm_open = false;
        break;
      }
    }

    if (redactor.file_rename_popup_open) {
      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetAlign(0.5f, 0.5f);
        ui.BeginColumn();
          ui.SetBorder(0x555555FF);
          ui.SetColor(0x222222EE);
          ui.SetPadding(20, 20);
          ui.BeginRow();
            ui.MediaText("font.ui", "Rename:", 0xFFFFFFFF);
          ui.End();
          ui.BeginRow();
            ui.SetColor(0x111111FF);
            ui.SetBorder(0x555555FF);
            ui.SetPadding(5, 5);
            ui.SetDims(ui.DimPx(300), ui.DimAuto());
            ui.MediaText("font.ui", redactor.file_rename_input, 0xFFFFFFFF);
          ui.End();
        ui.End();
      ui.End();
    }

    if (redactor.file_create_popup_open) {
      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetAlign(0.5f, 0.5f);
        ui.BeginColumn();
          ui.SetBorder(0x555555FF);
          ui.SetColor(0x222222EE);
          ui.SetPadding(20, 20);
          ui.BeginRow();
            ui.MediaText("font.ui", "Create File in " + FS::GetFileName(redactor.file_create_target_dir) + ":", 0xFFFFFFFF);
          ui.End();
          ui.BeginRow();
            ui.SetColor(0x111111FF);
            ui.SetBorder(0x555555FF);
            ui.SetPadding(5, 5);
            ui.SetDims(ui.DimPx(300), ui.DimAuto());
            ui.MediaText("font.ui", redactor.file_create_input, 0xFFFFFFFF);
          ui.End();
        ui.End();
      ui.End();
    }

    if (redactor.show_search) {
      int window_w, window_h;
      SDL_GetWindowSize(redactor.sdl_window, &window_w, &window_h);

      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetPadding((window_w / redactor.scale) - 340, 10);
        ui.BeginColumn();
          ui.SetBorder(0x555555FF);
          ui.SetColor(0x222222EE);
          ui.SetPadding(8, 6);
          ui.BeginRow();
            ui.MediaText("font.ui", "Find:", 0xAAAAAAFF);
            ui.InsertGap(8, 8);
            std::string q_display = redactor.search_buf[0] ? redactor.search_buf : "Type to search...";
            ui.MediaText("font.ui", q_display, redactor.search_buf[0] ? 0xFFFFFFFF : 0x888888FF);
            ui.InsertGap(15, 15);
            if (!redactor.search_matches.empty()) {
              ui.MediaText("font.ui", TempStringBuf::Fmt("[%d/%d]", (int)redactor.search_match_index + 1, (int)redactor.search_matches.size()), 0x88FF88FF);
            } else if (redactor.search_buf[0] != '\0') {
              ui.MediaText("font.ui", "[No matches]", 0xFF8888FF);
            }
          ui.End();
        ui.End();
      ui.End();
    }

}

static void PutActionMenu(Redactor &redactor, UiBuilder &ui)
{
  if (redactor.action_menu_open) {
    std::string query = redactor.action_menu_search;
    for (auto &c : query) c = std::tolower(c);

    auto fuzzy_match = [](std::string_view query, std::string_view text) -> bool {
      if (query.empty()) return true;
      size_t i = 0;
      for (char c : text) {
        if (std::tolower(c) == query[i]) {
          i++;
          if (i == query.size()) return true;
        }
      }
      return false;
    };

    struct ActionItem {
      std::string_view label;
      std::function<void()> cb;
    };

    std::vector<ActionItem> all_actions;
    all_actions.push_back({"New File (Ctrl+N)", [&redactor]() { OpenFile(redactor, ""); }});
    all_actions.push_back({"Open File... (Ctrl+O)", [&redactor]() { redactor.OpenFileDialog(); }});
    all_actions.push_back({"Open Folder...", [&redactor]() { OpenFolderDialog(redactor); }});
    all_actions.push_back({"Open Home View", [&redactor]() { redactor.editor_controller.OpenHome(*redactor.lsp_service, redactor.hl); }});
    all_actions.push_back({"Open Settings", [&redactor]() { redactor.editor_controller.OpenSettings(*redactor.lsp_service, redactor.hl); }});
    all_actions.push_back({"Open File (Built-in Picker)...", [&redactor]() { redactor.OpenFilePicker(FilePickerMode::OPEN_FILE); }});
    all_actions.push_back({"Open Folder (Built-in Picker)...", [&redactor]() { redactor.OpenFilePicker(FilePickerMode::OPEN_FOLDER); }});
    all_actions.push_back({"Save File (Ctrl+S)", [&redactor]() { SaveFile(redactor); }});
    all_actions.push_back({"Save As...", [&redactor]() { SaveFileDialog(redactor); }});
    all_actions.push_back({"View File Diff (Changes vs Disk)", [&redactor]() {
      auto *editor = redactor.GetEditor();
      if (editor && editor->file_target.is_file && !editor->file_target.filename.empty()) {
        auto disk_content = FS::ReadRawFileString(editor->file_target.filename);
        if (disk_content.has_value()) {
          std::string current_content = editor->buffer.GetRange(editor->buffer.GetWholeRange());
          std::string diff_str = DiffComputeUnified(*disk_content, current_content,
            editor->file_target.filename + " (disk)",
            editor->file_target.filename + " (working)");
          if (diff_str.empty()) {
            redactor.error_view.Error("Diff", "No differences found between buffer and disk file.");
          } else {
            try {
              auto diff = DiffParse(diff_str);
              auto [buf, ds] = DiffVisualize(diff);
              auto diff_editor = std::make_unique<Editor>(*redactor.lsp_service, redactor.hl, redactor.res.pack);
              diff_editor->is_diff = true;
              diff_editor->buffer = std::move(buf);
              diff_editor->diff_segments = ds;
              diff_editor->file_target.is_file = true;
              diff_editor->file_target.filename = editor->file_target.filename + ".diff";
              diff_editor->is_dirty = false;
              diff_editor->Focus();
              redactor.editor_controller.editors.push_back(std::move(diff_editor));
              redactor.editor_controller.selected_editor = redactor.editor_controller.editors.size() - 1;
            } catch (const std::exception &e) {
              redactor.error_view.Error("Diff Error", e.what());
            }
          }
        }
      }
    }});
    all_actions.push_back({"Git: Open Source Control Sidebar", [&redactor]() {
      redactor.show_sidebar = true;
      redactor.sidebar_view = SidebarViewKind::GIT;
    }});
    all_actions.push_back({"Git: Stage All Changes", [&redactor]() {
      std::string search_dir = ".";
      if (redactor.file_tree.has_value() && redactor.file_tree->GetRoot()) {
        search_dir = redactor.file_tree->GetRoot()->path.string();
      }
      auto repo = GitService::DetectRepo(search_dir);
      if (repo.has_value()) {
        GitService::StageAll(*repo);
        redactor.git_info = GitService::GetRepoInfo(*repo);
      }
    }});
    all_actions.push_back({"Find in File (Ctrl+F)", [&redactor]() {
      redactor.show_search = true;
      redactor.search_buf[0] = '\0';
      redactor.search_matches.clear();
      redactor.search_match_index = 0;
    }});
    all_actions.push_back({"Search in Files (Ctrl+Shift+F)", [&redactor]() {
      redactor.show_sidebar = true;
      redactor.sidebar_view = SidebarViewKind::SEARCH;
      redactor.search_view.input_focused = true;
      redactor.search_view.path_focused = false;
      if (redactor.search_view.path.empty() && redactor.file_tree.has_value() && redactor.file_tree->GetRoot()) {
        redactor.search_view.path = redactor.file_tree->GetRoot()->path.string();
      }
    }});
    all_actions.push_back({"Toggle Minimap (Ctrl+M)", [&redactor]() { redactor.show_minimap = !redactor.show_minimap; }});
    all_actions.push_back({"Toggle Word Wrap", [&redactor]() {
      auto *editor = redactor.GetEditor();
      if (editor) {
        editor->word_wrap = !editor->word_wrap;
        if (editor->word_wrap) {
          editor->target_scroll_x = 0;
          editor->view.scroll_x = 0;
        }
      }
    }});
    all_actions.push_back({"Toggle Terminal", [&redactor]() { redactor.show_term = !redactor.show_term; }});
    all_actions.push_back({"Toggle Sidebar", [&redactor]() { redactor.show_sidebar = !redactor.show_sidebar; }});
    all_actions.push_back({"Close Tab (Ctrl+W)", [&redactor]() { CloseTab(redactor, redactor.editor_controller.selected_editor); }});
    all_actions.push_back({"Exit Redactor (Ctrl+Q)", [&redactor]() {
      if (redactor.editor_controller.IsDirty()) {
        redactor.unsaved_changes_exit = true;
      } else {
        redactor.quit = true;
      }
    }});

    std::vector<ActionItem> matching_actions;
    for (const auto &act : all_actions) {
      if (fuzzy_match(query, act.label)) {
        matching_actions.push_back(act);
      }
    }

    int win_w, win_h;
    SDL_GetWindowSize(redactor.sdl_window, &win_w, &win_h);
    F32 viewport_h = (redactor.scale > 0.0f) ? ((F32)win_h / redactor.scale) : (F32)win_h;
    F32 max_allowed_h = viewport_h * 0.80f;

    const F32 row_h = 38.0f;
    size_t row_count = 1 + (matching_actions.empty() ? 1 : matching_actions.size());
    F32 content_h = (F32)row_count * row_h;
    F32 menu_w = 450.0f;
    F32 menu_h = Math::Min(content_h, max_allowed_h);
    if (menu_h < row_h) menu_h = row_h;

    ActionMenu action_menu(ui, menu_w, menu_h);
    bool exec_trigger = redactor.action_menu_execute;
    redactor.action_menu_execute = false;
    bool any_hovered = false;

    ui.BeginRow();
    ui.SetID("action_menu_search_row");
    ui.SetPadding(10, 10);
    ui.SetBorder(0, 0, 1, 0);
    ui.SetColor(0x222222FF);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    std::string search_str = redactor.action_menu_search;
    std::string search_display = "> " + (search_str.empty() ? "Search actions..." : search_str);
    ui.MediaText("font.ui", search_display, search_str.empty() ? 0x888888FF : 0xFFFFFFFF);
    ui.End();

    if (matching_actions.empty()) {
      ui.BeginRow();
      ui.SetID("action_menu_no_matches");
      ui.SetPadding(10, 10);
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", "No matching actions", 0x888888FF);
      ui.End();
    } else {
      IZ item_idx = 0;
      for (auto &act : matching_actions) {
        bool is_sel = (item_idx == redactor.action_menu_selected);
        if (action_menu.PutAction(act.label, act.cb, is_sel, exec_trigger)) {
          any_hovered = true;
        }
        item_idx++;
      }
    }

    IZ count = (IZ)matching_actions.size();
    if (redactor.action_menu_selected >= count) {
      redactor.action_menu_selected = count > 0 ? count - 1 : 0;
    }

    redactor.action_menu_open = action_menu.open;
    redactor.action_menu_hovered = any_hovered;
    redactor.action_menu_item_count = count;
  }

  if (redactor.file_tree_is_dragging && !redactor.file_tree_drag_path.empty()) {
      ui.BeginRow();
        ui.SetID("dnd_overlay");
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(8, 4);
        ui.SetColor(0x224466DD);
        ui.SetBorder(0x4488FFCC);
        std::string drag_label = "Moving: " + FS::GetFileName(redactor.file_tree_drag_path);
        if (!redactor.file_tree_drop_target.empty()) {
          drag_label += " -> " + FS::GetFileName(redactor.file_tree_drop_target);
        }
        ui.MediaText("font.ui", drag_label, 0xFFFFFFFF);
      ui.End();
    }

    redactor.DisplayFilePicker(ui);
}

static void RenderFrame(Redactor &redactor, UiBuilder &ui)
{
  TTF_SetFontSize(redactor.res.pack.GetFont("font.ui"), redactor.scale*20);
  TTF_SetFontSize(redactor.res.pack.GetFont("font.code"), redactor.scale*20*redactor.font_scale);

  UiBuilderResult ui_result = ui.Leak();
  LayoutResult layout_result = Layout(&ui_result, &redactor.focus, redactor.scale);

  GfxBuilder gfx = GfxBuilder::Begin();

  for (UZ i = 0; i < layout_result.count; i++) {
    LayoutResultObj *obj = &layout_result.results[i];

    if (obj->element->hash != 0) {
      redactor.focus.AddElement(obj->element->hash, obj->rect, obj->clip_rect);
    }

    AddCommandFromLayoutResult(&gfx, obj);

    if (redactor.GetEditor() && obj->element->id == "editor") {
      auto editor = redactor.GetEditor();
      if (!editor->is_home && !editor->is_settings) {
        editor->is_hovered = redactor.focus.IsHovered(obj->element->hash);
        editor->SetRect(obj->rect);

        if (redactor.search_view.pending_nav) {
          redactor.search_view.pending_nav = false;
          int line0 = redactor.search_view.pending_line;
          int col   = redactor.search_view.pending_column;
          int qlen  = (int)redactor.search_view.pending_query.size();
          editor->cursor_a = {line0, col};
          editor->cursor_b = {line0, col + qlen};
          editor->CenterScrollToCursor();
          editor->Focus();
        }

        editor->Draw(gfx, redactor.res.pack);
      }
      if (redactor.show_sidebar) {
        redactor.sidebar_edge_x = obj->rect.x;
      }
    }
    if (redactor.GetEditor() && redactor.show_minimap && obj->element->id == "minimap") {
      redactor.minimap_rect = obj->rect;
      auto editor = redactor.GetEditor();
      F32 line_height = TTF_GetFontSize(redactor.res.pack.GetFont("font.code")) * 1.5f;
      F32 content_height = line_height * editor->buffer.line_count;
      const auto &segments = !editor->is_diff ? editor->ts.GetSegments() : editor->diff_segments;
      DrawMinimap(gfx, obj->rect, editor->buffer, segments,
                  editor->view.scroll, content_height, editor->rect.h, editor->hl);
    }
    if (redactor.show_term && obj->element->id == "term") {
      redactor.terminal_ui->is_focused = redactor.focus.IsFocused(obj->element->hash);
      redactor.terminal_ui->SetViewport(obj->rect, redactor.res.pack);
      redactor.terminal_ui->Draw(redactor.res.pack, gfx);
      redactor.terminal_edge_y = obj->rect.y;
      redactor.terminal_bottom_y = obj->rect.y + obj->rect.h;
      redactor.terminal_left_x = obj->rect.x;
      redactor.terminal_right_x = obj->rect.x + obj->rect.w;
    }
  }

  GfxBuffer *gfx_buffer = gfx.End();
  redactor.gfx.Render(gfx_buffer, &redactor.res.pack);
  gfx.Free();
  ui.Free();
  free(layout_result.results);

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

auto Redactor::Frame() -> SDL_AppResult
{
  FlushOpenFileQueue(*this);
  this->lsp_service->Update();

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

    ui.End();
  ui.End();

  RenderFrame(*this, ui);

  if (quit) {
    if (this->editor_controller.IsDirty()) {
      this->unsaved_changes_exit = true;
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
