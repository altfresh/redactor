#include "RedactorWindow.hpp"
#include "UI/PixelScale.hpp"
#include "Basics/Paths.hpp"
#include "RedactorApp.hpp"
#include "Ext/TreeSitterExtension.hpp"
#include "Redactor/RegisterBuiltinCommands.hpp"
#include "Basics/TempStringBuf.hpp"
#include "Redactor/ActionMenu.hpp"
#include "Redactor/ContextMenu.hpp"
#include "Redactor/Popup.hpp"
#include "Redactor_Views.hpp"
#include "Redactor/StatusBar.hpp"
#include "Redactor/TabView.hpp"
#include "SDL3/SDL_dialog.h"
#include "Doctor/Doctor.hpp"
#include "Basics/FS.hpp"
#include "UI/Builder.hpp"
#include "UI/Layout.hpp"
#include "Button.hpp"
#include "TextEngine/Minimap.hpp"
#include "Basics/StringSearch.hpp"
#include "TextEngine/Diff.hpp"
#include "TextEngine/DiffVis.hpp"
#include <string_view>
#include <set>
#include <algorithm>

// Use AssertSDL from RedactorApp.cpp (in same amalgam)
namespace RedactorApp_ns {
  extern void AssertSDL(bool test, const char *message);
}
using RedactorApp_ns::AssertSDL;

namespace {
  struct SaveFileContext
  {
    I64 tab_id;
    CmdBuf &cmd_buf;
  };
}

struct TooltipReg { U64 hash; ConstCStr text; };
static std::vector<TooltipReg> s_tooltip_regs;

static void EnsureEditorInTabs(RedactorWindow &window, int editor_index)
{
  if (editor_index < 0) return;
  DockNode *leaf = window.dock.GetActiveLeaf();
  if (!leaf) leaf = window.dock.root.get();
  if (!leaf) return;

  auto it = std::find(leaf->tabs.begin(), leaf->tabs.end(), editor_index);
  if (it == leaf->tabs.end()) {
    leaf->tabs.push_back(editor_index);
    leaf->active_tab_index = leaf->tabs.size() - 1;
  } else {
    leaf->active_tab_index = std::distance(leaf->tabs.begin(), it);
  }
  leaf->editor_index = editor_index;
}

static void ReorderTab(RedactorWindow &window, uint64_t from_leaf_id, int from_pos, uint64_t to_leaf_id, int to_pos)
{
  bool from_leaf_emptied = false;
  window.dock.ReorderTab(from_leaf_id, from_pos, to_leaf_id, to_pos, &from_leaf_emptied);

  // Dragging the last tab out of a pane into another one emptied it —
  // close it (merging its sibling back up) instead of leaving an empty
  // leaf behind. Left unhandled, an empty leaf isn't invalid, just
  // pointless: it renders with editor_index == -1, which the per-leaf
  // editor-area fallback (PutDockNode) draws as the Home screen — so a
  // split pane you dragged your only tab out of would sit there showing
  // Home instead of disappearing in favor of whatever's left, which is
  // what this was reported as.
  if (from_leaf_emptied && window.dock.LeafCount() > 1) {
    window.pending_close_leaves.push_back(from_leaf_id);
  }
}

static std::string GetProjectRoot(RedactorWindow &window)
{
  if (window.file_tree.has_value() && window.file_tree->GetRoot()) {
    return window.file_tree->GetRoot()->path.string();
  }
  return ".";
}

#ifdef REDACTOR_WEB
// Copies a dropped file into `dir` (picking a free "name (n).ext" if taken)
// and returns its new path, or the original path if the copy fails.
static std::string ImportDroppedFile(const std::string &dir, const std::string &src)
{
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path from(src);
  if (fs::absolute(from, ec).parent_path() == fs::absolute(dir, ec)) return src;

  std::string stem = from.stem().string(), ext = from.extension().string();
  fs::path to = fs::path(dir) / from.filename();
  for (int n = 2; fs::exists(to, ec); n++) {
    to = fs::path(dir) / (stem + " (" + std::to_string(n) + ")" + ext);
  }
  // A copy, not a rename: the source is on a different mount (EXDEV).
  if (!fs::copy_file(from, to, ec)) {
    Doctor::LogWarning("Couldn't import dropped file %s: %s", src.c_str(), ec.message().c_str());
    return src;
  }
  fs::remove(from, ec);
  return to.string();
}
#endif

static void OpenDiffEditor(RedactorWindow &window, Buffer buf,
                           std::vector<TextLine> segments,
                           const std::string &filename,
                           bool is_file = true)
{
  std::string target_name = filename + (is_file ? ".diff" : "");
  for (int i = 0; i < (int)window.app->editor_controller.editors.size(); i++) {
    auto &existing = window.app->editor_controller.editors[i];
    if (existing && existing->is_diff && existing->file_target.filename == target_name) {
      existing->buffer = std::move(buf);
      existing->diff_segments = std::move(segments);
      existing->Focus();
      EnsureEditorInTabs(window, i);
      return;
    }
  }

  auto ed = std::make_unique<Editor>(*window.app->lsp_service, window.app->hl,
                                     window.res.pack, window.app->ext_registry);
  ed->is_diff = true;
  ed->buffer = std::move(buf);
  ed->diff_segments = std::move(segments);
  ed->file_target.is_file = is_file;
  ed->file_target.filename = target_name;
  ed->is_dirty = false;
  ed->Focus();
  window.app->editor_controller.editors.push_back(std::move(ed));
  EnsureEditorInTabs(window, (int)window.app->editor_controller.editors.size() - 1);
}

static void OpenFile(RedactorWindow &window, std::string_view file)
{
  window.open_file_que.Send({(U8*)file.data(), file.size()});
}

static void OpenFileCallback(void *userdata, const char *const *filelist, int /*filter*/)
{
  RedactorWindow *window = (RedactorWindow*)userdata;
  if (!filelist) {
    const char *err = SDL_GetError();
    Doctor::LogWarning("SDL file dialog failed/unavailable: %s. Opening built-in picker fallback.", (err && err[0]) ? err : "None");
    if (window) {
      window->OpenFilePicker(window->pending_dialog_mode);
    }
    return;
  }

  for (UZ i = 0; filelist[i]; i++) {
    OpenFile(*window, filelist[i]);
  }
}

static void SaveFileCallback(void *userdata, const char *const *filelist, int /*filter*/)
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

// Find the first dirty tab in this window, or -1 if none
static int FindFirstDirtyTab(RedactorWindow &window)
{
  for (DockNode *leaf : window.dock.GetAllLeaves()) {
    for (int idx : leaf->tabs) {
      if (window.app->editor_controller.IsDirty(idx)) return idx;
    }
  }
  return -1;
}

// Single entry point for closing a window.
// If unsaved tabs exist, starts the per-tab unsaved dialog sequence.
// Otherwise sets pending_close immediately.
static void RequestCloseWindow(RedactorWindow &window)
{
  int dirty = FindFirstDirtyTab(window);
  if (dirty >= 0) {
    window.unsaved.closing_window = true;
    window.unsaved.changes = true;
    window.unsaved.file_index = dirty;
    window.popup_nav.selected = 1;  // default to "No" so accidental Enter doesn't discard work
  } else {
    window.pending_close = true;
  }
}

static void OpenEmptyFile(RedactorWindow &window)
{
  window.open_file_que.Send({});
}

void RedactorWindow::OpenFileDialog()
{
  this->pending_dialog_mode = FilePickerMode::OPEN_FILE;
#ifdef REDACTOR_WEB
  this->OpenFilePicker(FilePickerMode::OPEN_FILE);
#else
  SDL_ShowOpenFileDialog(OpenFileCallback, this, this->sdl_window, NULL, 0, NULL, true);
#endif
}

static void SaveFileDialog(RedactorWindow &window)
{
#ifndef REDACTOR_WEB
  DockNode *leaf = window.dock.GetActiveLeaf();
  IZ tab_id = (leaf && leaf->editor_index >= 0) ? leaf->editor_index : -1;
  auto ctx = new SaveFileContext{tab_id, window.cmd_buf};
  SDL_ShowSaveFileDialog(SaveFileCallback, ctx, window.sdl_window, NULL, 0, NULL);
#endif
}

static void SaveFile(RedactorWindow &window)
{
  if (window.GetEditor()) {
    if (!window.GetEditor()->Save()) {
      SaveFileDialog(window);
    } else {
      Editor *editor = window.GetEditor();
      std::string fname = editor->file_target.filename;
      Doctor::LogInfo("Saved %s", fname.c_str());
      // A successful save means there's no unsaved-draft to recover anymore;
      // otherwise a stale pre-save snapshot could outlive the save and later
      // get offered back as if it were still unsaved work.
      window.app->crash_recovery.ClearBuffer(fname);
      window.app->crash_recovery.RecordHistory(
        fname, editor->buffer.GetRange(editor->buffer.GetWholeRange()), "Saved file");
    }
  }
}

void TryOpenFile(RedactorWindow &window, std::string_view fname)
{
  size_t editor_count_before = window.app->editor_controller.editors.size();

  if (fname.empty()) {
    window.app->editor_controller.OpenPath(*window.app->lsp_service, window.app->hl, "");
  } else {
    window.app->editor_controller.OpenPath(*window.app->lsp_service, window.app->hl, std::string(fname));
  }

  int editor_index = -1;
  size_t editor_count_after = window.app->editor_controller.editors.size();

  if (editor_count_after > editor_count_before) {
    // New editor was created at the end
    editor_index = (int)(editor_count_after - 1);
  } else {
    // Existing editor was reused - find the one OpenPath focused
    for (int i = 0; i < (int)editor_count_after; i++) {
      if (window.app->editor_controller.editors[i]->is_focus_request) {
        editor_index = i;
        break;
      }
    }
  }

  if (editor_index >= 0) {
    EnsureEditorInTabs(window, editor_index);
  }
}

void TryOpenNewBuffer(RedactorWindow &window, std::string_view initial_content)
{
  TryOpenFile(window, "");
  auto *ed = window.GetEditor();
  if (ed && !initial_content.empty()) {
    // Through the editor's edit path, not the buffer directly: one undo step,
    // extensions see the edit, and the buffer counts as unsaved, so closing
    // the tab asks before dropping the content.
    ed->Insert(initial_content);
    ed->cursor_a = {0, 0};
    ed->cursor_b = {0, 0};
  }
}

static void FlushOpenFileQueue(RedactorWindow &window)
{
  MsgQue::Packet msg;
  while (window.open_file_que.Peek(msg)) {
    std::string_view fname((char*)msg.data(), msg.size());
    if (FS::IsDir(std::string(fname))) {
      Doctor::LogInfo("Root dir: %s\n", fname.data());
      window.file_tree = FileTree(std::string(fname), window.app->config.editor.file_exclude);
      window.app->crash_recovery.Init(std::string(fname));
      window.app->editor_controller.crash_recovery = &window.app->crash_recovery;
      window.app->dap.cpp_debug_target = window.app->crash_recovery.GetSessionState("dap.cpp_target").value_or("");
      window.dap_target_input.buf = window.app->dap.cpp_debug_target;
      window.dap_target_input.cursor = window.dap_target_input.buf.size();
      window.layout.show_sidebar = true;
      window.layout.show_sidebar_panel = true;
      window.sidebar_view = SidebarViewKind::FILE_TREE;
    } else {
      TryOpenFile(window, fname);
    }
  }
}

void RedactorWindow::SelectMatch(IZ index, bool center_scroll)
{
  auto *editor = this->GetEditor();
  if (!editor || index < 0 || index >= (IZ)this->search.matches.size()) return;
  auto m = this->search.matches[index];
  editor->cursor_b = m.from;
  editor->cursor_a = m.to;
  if (center_scroll) editor->CenterScrollToCursor();
}

void RedactorWindow::UpdateSearchMatches()
{
  this->search.matches.clear();
  this->search.match_index = 0;

  auto *editor = this->GetEditor();
  if (!editor || this->search.buf.buf.empty()) return;

  std::string_view query = this->search.buf.buf;
  if (query.empty()) return;

  for (IZ l = 0; l < (IZ)editor->buffer.lines.size(); l++) {
    std::string_view line_text(editor->buffer.lines[l].data);
    for (auto &[pos, len] : FindAllMatches(line_text, query, this->search.match_case)) {
      BufferCurs from = { (int)l, (int)pos };
      BufferCurs to = { (int)l, (int)(pos + len) };
      this->search.matches.push_back({ from, to });
    }
  }

  if (!this->search.matches.empty()) {
    this->SelectMatch(0);
  }
}

void RedactorWindow::SearchNextMatch()
{
  if (this->search.matches.empty()) return;
  this->search.match_index = (this->search.match_index + 1) % this->search.matches.size();
  this->SelectMatch(this->search.match_index);
}

void RedactorWindow::SearchPrevMatch()
{
  if (this->search.matches.empty()) return;
  if (this->search.match_index == 0) {
    this->search.match_index = this->search.matches.size() - 1;
  } else {
    this->search.match_index--;
  }
  this->SelectMatch(this->search.match_index);
}

void RedactorWindow::ReplaceCurrentMatch()
{
  auto *editor = this->GetEditor();
  if (!editor || this->search.matches.empty() || this->search.match_index >= (IZ)this->search.matches.size()) return;

  this->SelectMatch(this->search.match_index);
  editor->action_log.NewBatch();
  editor->Insert(this->search.replace_buf.buf);
  this->UpdateSearchMatches();
}

void RedactorWindow::ReplaceAllMatches()
{
  auto *editor = this->GetEditor();
  if (!editor || this->search.matches.empty()) return;

  std::string replacement = this->search.replace_buf.buf;
  editor->action_log.NewBatch();
  for (int i = (int)this->search.matches.size() - 1; i >= 0; --i) {
    this->SelectMatch(i, false);
    editor->Insert(replacement);
  }
  this->UpdateSearchMatches();
}

void RedactorWindow::OpenFilePicker(FilePickerMode mode, std::string initial_dir)
{
  this->file_picker.mode = mode;
  if (!initial_dir.empty() && FS::IsDir(initial_dir)) {
    this->file_picker.current_dir = initial_dir;
  } else if (this->file_tree.has_value() && this->file_tree->GetRoot()) {
    this->file_picker.current_dir = GetProjectRoot(*this);
  } else {
    std::error_code ec;
    auto cur = std::filesystem::current_path(ec);
    this->file_picker.current_dir = ec ? "." : cur.string();
  }
  this->file_picker.path_input.buf.clear(); this->file_picker.path_input.cursor = 0;
  this->file_picker.path_input.focused = true;
  this->file_picker.selected_index = 0;
}

void RedactorWindow::DisplayFilePicker(UiBuilder &ui)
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
  RedactorWindow *window = (RedactorWindow*)data;
  if (!window) return SDL_HITTEST_NORMAL;

  SDL_HitTestResult result = SDL_HITTEST_NORMAL;

  F32 px = (F32)area->x * window->pixel_ratio;
  F32 py = (F32)area->y * window->pixel_ratio;

  if (window->focus.GetImmediateHoverHash({px, py}) == window->titlebar_hash) {
    result = SDL_HITTEST_DRAGGABLE;
  }

  int window_w, window_h;
  SDL_GetWindowSize(win, &window_w, &window_h);

  if (!(SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED)) {
    SDL_HitTestResult _result = WithinHittableArea(area, window_w, window_h, 10);
    if (_result != SDL_HITTEST_NORMAL) {
      // Only the top edge/corners sit under real titlebar buttons (file
      // menu icons, minimize/maximize/close) — don't let those resize
      // zones steal clicks from them. Left/right/bottom never have small
      // buttons flush against the physical edge, but editor/sidebar/
      // terminal content is interactive and does reach those edges, so
      // excluding "any interactive element" there blocked edge resize
      // entirely.
      bool near_top = (_result == SDL_HITTEST_RESIZE_TOP || _result == SDL_HITTEST_RESIZE_TOPLEFT || _result == SDL_HITTEST_RESIZE_TOPRIGHT);
      bool over_button = false;
      if (near_top) {
        U64 hover_hash = window->focus.GetImmediateHoverHash({px, py});
        over_button = hover_hash != 0 && hover_hash != window->titlebar_hash;
      }
      if (!over_button) {
        result = _result;
      }
    }
  }

  return result;
}

static void OpenFolderDialog(RedactorWindow &window)
{
  window.pending_dialog_mode = FilePickerMode::OPEN_FOLDER;
#ifdef REDACTOR_WEB
  window.OpenFilePicker(FilePickerMode::OPEN_FOLDER);
#else
  SDL_ShowOpenFolderDialog(OpenFileCallback, &window, window.sdl_window, NULL, false);
#endif
}

// Close editor at index i and adjust all windows' dock trees
static void ForceCloseTab(RedactorWindow &window, IZ i)
{
  // Remove from this window only
  std::vector<uint64_t> leaves_to_close;
  auto leaves = window.dock.GetAllLeaves();
  for (auto *leaf : leaves) {
    auto it = std::remove(leaf->tabs.begin(), leaf->tabs.end(), (int)i);
    if (it != leaf->tabs.end()) {
      leaf->tabs.erase(it, leaf->tabs.end());
    }
    if (leaf->active_tab_index >= leaf->tabs.size() && !leaf->tabs.empty()) {
      leaf->active_tab_index = leaf->tabs.size() - 1;
    }
    if (leaf->editor_index == (int)i) {
      leaf->editor_index = leaf->tabs.empty() ? -1 : leaf->tabs[leaf->active_tab_index];
    }
    if (leaf->tabs.empty() && window.dock.LeafCount() > 1) {
      leaves_to_close.push_back(leaf->id);
    }
  }
  for (uint64_t lid : leaves_to_close) {
    window.dock.CloseLeaf(lid);
  }

  // Check if any other window still references this editor
  bool still_referenced = false;
  for (auto &win : window.app->windows) {
    for (auto *leaf : win->dock.GetAllLeaves()) {
      if (std::find(leaf->tabs.begin(), leaf->tabs.end(), (int)i) != leaf->tabs.end()) {
        still_referenced = true;
        break;
      }
    }
    if (still_referenced) break;
  }

  if (!still_referenced) {
    // No window has this editor — remove it and shift indices
    window.app->editor_controller.CloseTab(i);
    for (auto &win : window.app->windows) {
      for (auto *leaf : win->dock.GetAllLeaves()) {
        for (auto &tab_idx : leaf->tabs) {
          if (tab_idx > (int)i) tab_idx--;
        }
        if (leaf->editor_index > (int)i) {
          leaf->editor_index--;
        }
      }
    }
  }
}

void OpenEditorTab(RedactorWindow &window, std::unique_ptr<Editor> editor)
{
  editor->Focus();
  window.app->editor_controller.editors.push_back(std::move(editor));
  EnsureEditorInTabs(window, (int)window.app->editor_controller.editors.size() - 1);
}

void CloseEditorEverywhere(RedactorApp &app, Editor *editor)
{
  auto index_of = [&]() -> IZ {
    auto &editors = app.editor_controller.editors;
    for (IZ i = 0; i < (IZ)editors.size(); i++) {
      if (editors[i].get() == editor) return i;
    }
    return -1;
  };
  // ForceCloseTab drops it from one window's docks, and destroys it once no
  // window shows it any more.
  for (auto &win : app.windows) {
    IZ i = index_of();
    if (i < 0) return;
    ForceCloseTab(*win, i);
  }
  if (IZ i = index_of(); i >= 0 && app.windows.empty()) {
    app.editor_controller.CloseTab(i);
  }
}

void CloseFinishedReviews(RedactorApp &app)
{
  for (;;) {
    Editor *done = nullptr;
    for (auto &ed : app.editor_controller.editors) {
      if (ed->review && ed->review->finished) { done = ed.get(); break; }
    }
    if (!done) return;
    CloseEditorEverywhere(app, done);
  }
}

// Closes one specific tab (leaf_id + position) without touching any other
// leaf that happens to have the same document open — unlike ForceCloseTab,
// which discards the editor from every leaf in the window (only right for
// "close this whole window", not "I clicked the X on this one tab").
// Only actually destroys the underlying Editor, and shifts every other
// tab's index down, once no leaf in any window references it anymore.
static void ForceCloseTabInstance(RedactorWindow &window, uint64_t leaf_id, size_t tab_position)
{
  DockNode *leaf = window.dock.FindNode(leaf_id);
  if (!leaf || !leaf->IsLeaf() || tab_position >= leaf->tabs.size()) return;
  int editor_index = leaf->tabs[tab_position];

  window.dock.CloseTab(leaf_id, tab_position);
  if (leaf->tabs.empty() && window.dock.LeafCount() > 1) {
    // Deferred: this can run mid-render (the tab bar's X button), where
    // freeing the leaf immediately would invalidate pointers the caller
    // still holds this frame. Drained once per frame — see
    // pending_close_leaves's other use site.
    window.pending_close_leaves.push_back(leaf_id);
  }

  bool still_referenced = false;
  for (auto &win : window.app->windows) {
    for (auto *l : win->dock.GetAllLeaves()) {
      if (std::find(l->tabs.begin(), l->tabs.end(), editor_index) != l->tabs.end()) {
        still_referenced = true;
        break;
      }
    }
    if (still_referenced) break;
  }

  if (!still_referenced) {
    window.app->editor_controller.CloseTab(editor_index);
    for (auto &win : window.app->windows) {
      for (auto *l : win->dock.GetAllLeaves()) {
        for (auto &tab_idx : l->tabs) {
          if (tab_idx > editor_index) tab_idx--;
        }
        if (l->editor_index > editor_index) l->editor_index--;
      }
    }
  }
}

// Single entry point for closing one tab instance (the tab bar's X button,
// Ctrl+W, the "Close" context menu item). Prompts via the unsaved-changes
// dialog first if the file is dirty, rather than closing immediately.
static void CloseTab(RedactorWindow &window, uint64_t leaf_id, size_t tab_position)
{
  DockNode *leaf = window.dock.FindNode(leaf_id);
  if (!leaf || !leaf->IsLeaf() || tab_position >= leaf->tabs.size()) return;
  int editor_index = leaf->tabs[tab_position];

  if (window.app->editor_controller.IsDirty(editor_index)) {
    window.unsaved.changes = true;
    window.unsaved.file_index = editor_index;
    window.unsaved.pending_leaf_id = leaf_id;
    window.unsaved.pending_tab_position = tab_position;
    window.popup_nav.selected = 1;  // default to "No" so accidental Enter doesn't discard work
  } else {
    ForceCloseTabInstance(window, leaf_id, tab_position);
  }
}

static bool PutIconButton(UiBuilder &ui, ConstCStr res_id, F32 size, ConstCStr id,
                          bool selected=false, ConstCStr tooltip=nullptr)
{
  bool pressed = false;

  ui.BeginRow();
    ui.SetID(id);
    if (tooltip) s_tooltip_regs.push_back({ui.current->hash, tooltip});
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

static void PutTooltips(RedactorWindow &window, UiBuilder &ui)
{
  // Find tooltip text for the currently hovered element
  ConstCStr tip_text = nullptr;
  U64 hovered = window.focus.hovered_element_hash;
  for (auto &reg : s_tooltip_regs) {
    if (reg.hash == hovered) {
      tip_text = reg.text;
      break;
    }
  }
  s_tooltip_regs.clear();

  if (!tip_text) {
    window.tooltip.hover_hash = 0;
    return;
  }

  // Reset timer when hovering a new element
  if (hovered != window.tooltip.hover_hash) {
    window.tooltip.hover_hash = hovered;
    window.tooltip.hover_start_ticks = SDL_GetTicks();
  }

  // Wait for delay
  Uint64 elapsed = SDL_GetTicks() - window.tooltip.hover_start_ticks;
  if (elapsed < RedactorWindow::TooltipState::DELAY_MS) return;

  // Suppress during modals
  if (window.action_menu.open || window.file_switcher.open || window.symbol_picker.open ||
      window.context_menu.open || window.tab_drag.dragging) return;

  // Render floating tooltip near cursor
  auto [out_w, out_h] = window.GetOutputSize();
  F32 tip_x = (F32)window.focus.mouse_x / window.scale + 12;
  F32 tip_y = (F32)window.focus.mouse_y / window.scale + 12;
  F32 log_win_w = (F32)out_w / window.scale;
  F32 log_win_h = (F32)out_h / window.scale;
  if (tip_x > log_win_w - 100) tip_x = log_win_w - 100;
  if (tip_y > log_win_h - 30) tip_y = log_win_h - 30;

  ui.BeginScreen();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetInteractive(false);
    ui.SetPadding(tip_x, tip_y);
    ui.BeginRow();
      ui.SetInteractive(false);
      ui.SetColor(0x333333EE);
      ui.SetBorder(0x666666FF);
      ui.SetPadding(6, 4);
      Rgba text_c = window.app->hl.GetOr(window.app->hl.Map("ui.text"), {0xCCCCCCFF}).color;
      ui.MediaText("font.ui", tip_text, text_c);
    ui.End();
  ui.End();
}

static void MaximizeOrRestore(SDL_Window *window)
{
  if (SDL_GetWindowFlags(window)&SDL_WINDOW_MAXIMIZED) {
    SDL_RestoreWindow(window);
  } else {
    SDL_MaximizeWindow(window);
  }
}

static void RenderFrame(RedactorWindow &window, UiBuilder &ui)
{
  window.res.pack.SetRenderFontSize("font.ui", window.scale*20);
  window.res.pack.SetRenderFontSize("font.ui.small", window.scale*15);
  window.res.pack.SetRenderFontSize("font.ui.bold", window.scale*20);
  window.res.pack.SetRenderFontSize("font.ui.italic", window.scale*20);
  window.res.pack.SetRenderFontSize("font.ui.code", window.scale*18);
  window.res.pack.SetRenderFontSize("font.code", window.scale*20*window.font_scale);
  window.res.pack.SetFontPhase(FontPhase::RENDER);

  UiBuilderResult ui_result = ui.Leak();
  LayoutResult layout_result = Layout(&ui_result, &window.focus, window.scale);

  GfxBuilder gfx = GfxBuilder::Begin(&window.gfx_buffer);

  // Set again below only if the active editor actually has a minimap this frame.
  // Otherwise the previous editor's rectangle stayed behind and swallowed clicks.
  window.minimap.rect = {};

  for (UZ i = 0; i < layout_result.count; i++) {
    LayoutResultObj *obj = &layout_result.results[i];

    if (obj->element->hash != 0) {
      window.focus.AddElement(obj->element->hash, obj->rect, obj->clip_rect);
    }

    AddCommandFromLayoutResult(&gfx, obj);

    if (obj->element->id.starts_with("leaf_")) {
      uint64_t leaf_id = 0;
      { std::string id_str(obj->element->id.substr(5)); if (!id_str.empty()) leaf_id = std::stoull(id_str); }
      DockNode *leaf = window.dock.FindNode(leaf_id);
      if (leaf) leaf->computed_rect = obj->rect;
    }
    
    if (obj->element->id.starts_with("editor_")) {
      uint64_t leaf_id = 0;
      { std::string id_str(obj->element->id.substr(7)); if (!id_str.empty()) leaf_id = std::stoull(id_str); }
      DockNode *leaf = window.dock.FindNode(leaf_id);
      // If unsplit (root is a leaf), follow active leaf's editor; otherwise -1 means empty/home
      DockNode *active_leaf = window.dock.GetActiveLeaf();
      int ei = (leaf && leaf->editor_index >= 0)
        ? leaf->editor_index
        : (leaf == active_leaf && active_leaf->editor_index >= 0 ? active_leaf->editor_index : -1);
      Editor *editor = leaf ? window.app->editor_controller.GetEditorAt(ei) : nullptr;
      if (editor && !editor->is_home && !editor->is_settings && !editor->is_keybindings) {
        editor->is_hovered = window.focus.IsHovered(obj->element->hash);
        editor->SetRect(obj->rect);
        editor->vim_mode = window.app->config.vim_mode;

        if (editor == window.GetEditor() && window.search_view.pending_nav) {
          window.search_view.pending_nav = false;
          int line0 = window.search_view.pending_line;
          int col   = window.search_view.pending_column;
          int qlen  = (int)window.search_view.pending_query.size();
          editor->cursor_a = {line0, col};
          editor->cursor_b = {line0, col + qlen};
          editor->CenterScrollToCursor();
          editor->Focus();
        }

        if (editor == window.GetEditor() && window.app->config.llm.enabled && !editor->is_diff) {
          Uint64 now_ticks = SDL_GetTicks();
          if (editor->ghost_pending && (now_ticks - editor->last_edit_time >= (Uint64)window.app->config.llm.debounce_ms)) {
            editor->ghost_pending = false;
            I32 start_line = std::max(0, editor->cursor_a.line - 100);
            I32 end_line = std::min((I32)editor->buffer.lines.size() - 1, editor->cursor_a.line + 50);

            std::string prefix = editor->buffer.GetRange({BufferCurs{start_line, 0}, editor->cursor_a});
            std::string suffix = editor->buffer.GetRange({editor->cursor_a, BufferCurs{end_line, editor->buffer.LineLength(end_line)}});

            editor->ghost_cursor = editor->cursor_a;
            editor->ghost_text.clear();
            editor->ghost_request_id = window.app->llm_service.RequestCompletion(prefix, suffix, editor->file_target.filename);
          }

          // Real-time streaming chunks
          LlmChunk chunk;
          while (window.app->llm_service.PollChunk(chunk)) {
            if (chunk.id == editor->ghost_request_id && chunk.success) {
              if (editor->cursor_a.line == editor->ghost_cursor.line && editor->cursor_a.column == editor->ghost_cursor.column) {
                editor->ghost_text += chunk.delta;
              }
            } else if (chunk.id == window.ai_edit.request_id && chunk.success) {
              window.ai_edit.proposed_code += chunk.delta;
              if (chunk.is_done) {
                window.ai_edit.is_generating = false;
                window.ai_edit.show_diff_preview = true;
              }
            }
          }

          LlmResponse llm_resp;
          while (window.app->llm_service.PollResponse(llm_resp)) {
            if (llm_resp.id == editor->ghost_request_id && llm_resp.success) {
              if (editor->cursor_a.line == editor->ghost_cursor.line && editor->cursor_a.column == editor->ghost_cursor.column) {
                editor->ghost_text = llm_resp.completion;
              }
            } else if (llm_resp.id == window.ai_edit.request_id) {
              window.ai_edit.is_generating = false;
              if (llm_resp.success) {
                window.ai_edit.proposed_code = llm_resp.completion;
                window.ai_edit.show_diff_preview = true;
              } else {
                window.error_view.Error("AI Edit Failed", llm_resp.error.empty() ? "Model returned no output" : llm_resp.error);
              }
            }
          }
        }

        // Sync DAP debugger state (breakpoints and execution pointer)
        if (editor == window.GetEditor() && editor->file_target.is_file && !editor->file_target.filename.empty()) {
          editor->breakpoints = window.app->dap.GetBreakpointLines(editor->file_target.filename);
          if (window.app->dap.state == DapSessionState::PAUSED && window.app->dap.stopped_file == editor->file_target.filename) {
            editor->execution_line = window.app->dap.stopped_line;
          } else {
            editor->execution_line = -1;
          }

          if (!editor->on_breakpoints_changed) {
            editor->on_breakpoints_changed = [&window](const std::string &file, const std::vector<int> &lines) {
              window.app->dap.breakpoints[file].clear();
              for (int l : lines) {
                window.app->dap.breakpoints[file].push_back({.line = l, .verified = true});
              }
              if (window.app->dap.client && window.app->dap.client->is_alive.load()) {
                window.app->dap.client->SetBreakpoints(file, lines);
              }
            };
          }
        }

        editor->Draw(gfx, window.res.pack);
      }
      if (window.layout.show_sidebar) {
        window.layout.sidebar_edge_x = obj->rect.x;
      }
    }
    if (window.minimap.show && obj->element->id.starts_with("minimap_")) {
      uint64_t leaf_id = 0;
      { std::string id_str(obj->element->id.substr(8)); if (!id_str.empty()) leaf_id = std::stoull(id_str); }
      DockNode *leaf = window.dock.FindNode(leaf_id);
      int ei = leaf ? leaf->editor_index : -1;
      auto editor = window.app->editor_controller.GetEditorAt(ei);
      
      if (editor && !editor->is_table) {
        if (leaf == window.dock.GetActiveLeaf()) {
          window.minimap.rect = obj->rect;
        }
      F32 line_height = TTF_GetFontSize(window.res.pack.GetFont("font.code")) * 1.5f;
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
      const auto *conflicts = !editor->is_diff ? &editor->conflict_blocks : nullptr;
      std::vector<BufferRange> selections;
      for (const auto &c : editor->GetAllCursors()) {
        selections.push_back(editor->buffer.SanitizeRange({std::min(c.active, c.anchor), std::max(c.active, c.anchor)}));
      }
      DrawMinimap(gfx, obj->rect, editor->buffer, segments,
                  editor->view.scroll, content_height, editor->rect.h, editor->hl, diffs, conflicts, &selections);
      }
    }
    if (window.layout.show_term && obj->element->id == "terminal_wrapper") {
      window.layout.terminal_edge_y = obj->rect.y;
    }
    if (window.layout.show_term && obj->element->id == "term") {
      auto *term = window.GetActiveTerminal();
      if (term) {
        if (term->focus_requested) {
          window.focus.focused_element_hash = obj->element->hash;
          term->focus_requested = false;
        }
        term->is_focused = window.focus.IsFocused(obj->element->hash);
        term->SetViewport(obj->rect, window.res.pack);
        term->Draw(window.res.pack, gfx);
      }
      window.layout.terminal_bottom_y = obj->rect.y + obj->rect.h;
      window.layout.terminal_left_x = obj->rect.x;
      window.layout.terminal_right_x = obj->rect.x + obj->rect.w;
    }
    if (obj->element->id == "statusbar") {
      window.layout.status_bar_top_y = obj->rect.y;
    }
  }

  // Propagate leaf rects up to split nodes for divider hit-testing
  window.dock.PropagateRects();

  gfx.End();
  window.gfx.Render(&window.gfx_buffer, &window.res.pack);
  ui.Free();

  if (!window.screenshot_and_exit_path.empty()) {
    SDL_Surface *surface = SDL_RenderReadPixels(window.sdl_renderer, NULL);
    if (surface) {
      SDL_SaveBMP(surface, window.screenshot_and_exit_path.c_str());
      SDL_DestroySurface(surface);
    }
    window.app->quit = true;
    return;
  }

  SDL_RenderPresent(window.sdl_renderer);

}

static void ProcessCommands(RedactorWindow &window)
{
  CmdBufRead read(window.cmd_buf);
  while (read.HasCmd()) {
    auto cmd = read.GetCmd();
    if (cmd == "editor:save") {
      auto tab_id = read.GetInt();
      auto filename = read.GetStr();
      window.app->editor_controller.SaveAs(tab_id, filename);
    } else {
      Doctor::LogError("Unknown command: %.*s", cmd.size(), cmd.data());
    }
  }

}

RedactorWindow::RedactorWindow(RedactorApp *app, const char *title, int w, int h)
  : app(app)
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
  this->shortcut_view.Register(Shortcut::Parse("ctrl+shift+O"), "Go to Symbol in Editor");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+T"), "Go to Symbol in Workspace");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+shift+C"), "Terminal Copy");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+shift+V"), "Terminal Paste");

  AssertSDL(SDL_CreateWindowAndRenderer(title, w, h, SDL_WINDOW_MOUSE_FOCUS|SDL_WINDOW_RESIZABLE|SDL_WINDOW_BORDERLESS|SDL_WINDOW_HIGH_PIXEL_DENSITY, &this->sdl_window, &this->sdl_renderer), "Couldn't create window/renderer");
#ifdef REDACTOR_WEB
  // Size the canvas to the page (or the iframe it's embedded in) and follow
  // the browser's resizes. Otherwise the canvas keeps the w x h drawing buffer
  // asked for above, stretched to whatever CSS gives it, until the first resize.
  // SDL ignores this when CSS sizes the canvas, so misc/shell_web.html doesn't.
  // Set after the renderer, not as a creation flag: creating the renderer
  // recreates the window, and SDL 3.4's fill-document teardown throws in the
  // browser when the first window is destroyed, leaving the canvas blank.
  SDL_SetWindowFillDocument(this->sdl_window, true);
#endif
#ifndef REDACTOR_WEB
  SDL_SetRenderVSync(this->sdl_renderer, 1);
#else
  // Deliberately not set on the web. SDL can't confirm a swap interval there, so it
  // falls back to emulating vsync by busy-waiting inside SDL_RenderPresent until 16.7 ms
  // have passed (87% of each frame's CPU in a profile), and setting vsync to 0 instead
  // moves the loop onto setTimeout. Leaving it alone keeps the browser's
  // requestAnimationFrame pacing and none of the busy-wait.
#endif
  this->sdl_textengine = TTF_CreateRendererTextEngine(this->sdl_renderer);
  AssertSDL(this->sdl_textengine, "Couldn't create text engine");
  SDL_SetRenderDrawBlendMode(this->sdl_renderer, SDL_BLENDMODE_BLEND);
  SDL_StartTextInput(this->sdl_window);
  SDL_SetWindowMinimumSize(this->sdl_window, 400, 200);

  this->gfx = GfxRenderer::Create(this->sdl_renderer, this->sdl_window, this->sdl_textengine);
  this->res = ResLoader::Create();
  this->res.AddFont("font.ui", this->app->config.font_ui, 20);
  this->res.AddFont("font.ui.small", this->app->config.font_ui, 15);
  // Synthesized from the regular face (TTF_STYLE_*), for markdown.
  this->res.AddFont("font.ui.bold", this->app->config.font_ui, 20, TTF_STYLE_BOLD);
  this->res.AddFont("font.ui.italic", this->app->config.font_ui, 20, TTF_STYLE_ITALIC);
  // The code font at UI size: font.code follows the editor's zoom as well.
  this->res.AddFont("font.ui.code", this->app->config.font_code, 18);
  this->res.AddFont("font.code", this->app->config.font_code, 20);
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
  this->res.AddSubImage("img.icons.home",         "img.icons", {64*16, 0, 64, 64});
  this->res.AddSubImage("img.icons.settings",     "img.icons", {64*17, 0, 64, 64});

  this->res.AddImage("img.logo", "assets/logo.png");
  this->res.Load(this->sdl_renderer);
  this->focus = FocusManager::Create();
  this->app->editor_controller.SetResources(this->res.pack);
  this->app->editor_controller.SetExtensionRegistry(this->app->ext_registry);

  this->pixel_ratio = SDL_GetWindowPixelDensity(this->sdl_window);
  if (this->pixel_ratio <= 0.0f) this->pixel_ratio = 1.0f;
  this->scale = this->app->config.ui_scale * this->pixel_ratio;
  this->font_scale = 1.0;

  TermColorscheme term_colorscheme = {};
  auto term_colorscheme_result = this->app->config.GetTermColorscheme();
  if (std::holds_alternative<Config::Error>(term_colorscheme_result)) {
    Doctor::LogWarning("Error loading colorscheme for terminal: %s", std::get<Config::Error>(term_colorscheme_result).c_str());
  } else {
    term_colorscheme = std::get<TermColorscheme>(term_colorscheme_result);
  }

  this->CreateTerminal();

  SDL_SetWindowHitTest(this->sdl_window, HitTest, this);

  this->cursor_default = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
  this->cursor_ew_resize = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE);
  this->cursor_ns_resize = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE);
  this->cursor_text = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT);
  this->cursor_pointer = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
}

void RedactorWindow::IndexWorkspaceForAi(const std::string &root_path)
{
  Doctor::LogInfo("AI Search: Starting background indexing of %s", root_path.c_str());
  this->app->job_pool.Enqueue([this, root_path]() {
    this->app->llm_service.retriever.IndexDirectory(root_path);
    Doctor::LogInfo("AI Search: Indexing finished: %zu chunks (%zu files) indexed.",
                    this->app->llm_service.retriever.GetChunkCount(),
                    this->app->llm_service.retriever.GetIndexedFileCount());
  });
}

RedactorWindow::~RedactorWindow()
{
  // Clean up editors that are only referenced by this window.
  // They hold ResourcePack& references to our res.pack which is about to
  // be destroyed, so they must be removed first.
  {
    // Collect editor indices unique to this window (not in any other window)
    std::set<int> my_tabs;
    for (auto *leaf : dock.GetAllLeaves()) {
      for (int tab_idx : leaf->tabs) my_tabs.insert(tab_idx);
    }
    
    std::vector<int> orphaned;
    for (int tab_idx : my_tabs) {
      bool still_referenced = false;
      for (auto &win : app->windows) {
        if (!win || win.get() == this || win->pending_close) continue;
        for (auto *leaf : win->dock.GetAllLeaves()) {
          if (std::find(leaf->tabs.begin(), leaf->tabs.end(), tab_idx) != leaf->tabs.end()) {
            still_referenced = true;
            break;
          }
        }
        if (still_referenced) break;
      }
      if (!still_referenced) {
        orphaned.push_back(tab_idx);
      }
    }

    // Sort descending so we can erase from back to front without invalidating earlier indices
    std::sort(orphaned.begin(), orphaned.end(), std::greater<int>());
    for (int idx : orphaned) {
      if (idx >= 0 && idx < (int)app->editor_controller.editors.size()) {
        app->editor_controller.editors.erase(app->editor_controller.editors.begin() + idx);
        // Shift indices in all surviving windows
        for (auto &win : app->windows) {
          if (!win || win.get() == this) continue;
          auto leaves = win->dock.GetAllLeaves();
          for (auto *leaf : leaves) {
            for (auto &t : leaf->tabs) {
              if (t > idx) t--;
            }
            if (leaf->editor_index > idx) {
              leaf->editor_index--;
            }
          }
        }
      }
    }
  }

  // If editor_controller.res points to our ResourcePack, redirect it
  // to a surviving window's ResourcePack (or nullptr if none remain).
  if (app->editor_controller.res == &this->res.pack) {
    app->editor_controller.res = nullptr;
    for (auto &win : app->windows) {
      if (win && win.get() != this && !win->pending_close) {
        app->editor_controller.res = &win->res.pack;
        break;
      }
    }
  }

  open_file_que.Del();
  terminals.clear();
  terminal_ui = nullptr;

  // Destroy resources that depend on the renderer before destroying it.
  // ResourcePack frees SDL_Textures and TTF_Fonts, GfxBuffer frees its
  // command array — all of which must happen while the renderer is alive.
  res.Destroy();
  gfx_buffer.Destroy();

  SDL_DestroyCursor(cursor_default);
  SDL_DestroyCursor(cursor_ew_resize);
  SDL_DestroyCursor(cursor_ns_resize);
  SDL_DestroyCursor(cursor_text);
  SDL_DestroyCursor(cursor_pointer);

  TTF_DestroyRendererTextEngine(sdl_textengine);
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

// After a file or folder moved from `from` to `to` (a move or a rename),
// points any open editor on it, or on a file inside a moved folder, at the
// new location, so saving doesn't recreate the file where it used to be.
static void RetargetEditors(RedactorApp &app, const std::string &from, const std::string &to)
{
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path old_path = fs::absolute(from, ec).lexically_normal();
  for (auto &ed : app.editor_controller.editors) {
    if (!ed->file_target.is_file) continue;
    fs::path rel = fs::absolute(ed->file_target.filename, ec).lexically_normal().lexically_relative(old_path);
    if (rel.empty() || *rel.begin() == "..") continue;
    ed->file_target.filename = (rel == ".") ? to : (fs::path(to) / rel).string();
  }
}

// Moves a file or folder into dst_dir (a file tree drag and drop).
static void MoveFileTreeItem(RedactorWindow &window, const std::string &src, const std::string &dst_dir)
{
  if (!window.file_tree.has_value()) return;
  if (!window.file_tree->MovePath(src, dst_dir)) {
    window.error_view.Error("Move failed", "Couldn't move " + FS::GetFileName(src) + " to " + dst_dir);
    return;
  }
  std::error_code ec;
  std::string name = std::filesystem::absolute(src, ec).lexically_normal().filename().string();
  RetargetEditors(*window.app, src, (std::filesystem::path(dst_dir) / name).string());
}

// A right-click in a pane's text area: that pane becomes the active one, and
// the cursor moves to the click unless it landed inside the selection, so
// Copy still copies the selection and the line actions apply to the clicked
// line.
static void TargetEditorAt(RedactorWindow &window, F32 x, F32 y)
{
  SDL_FPoint p = {x, y};
  for (DockNode *leaf : window.dock.GetAllLeaves()) {
    Editor *ed = window.app->editor_controller.GetEditorAt(leaf->editor_index);
    if (!ed || ed->is_home || ed->is_settings || ed->is_keybindings || ed->is_extension_detail || ed->table_view) continue;
    if (!SDL_PointInRectFloat(&p, &ed->rect)) continue;

    window.dock.active_leaf_id = leaf->id;
    BufferCurs at = ed->CursorAt(window.res.pack, x, y);
    BufferCurs lo = std::min(ed->cursor_a, ed->cursor_b), hi = std::max(ed->cursor_a, ed->cursor_b);
    if (!ed->extra_cursors.empty() || at < lo || at > hi) {
      ed->extra_cursors.clear();
      ed->cursor_a = ed->cursor_b = at;
    }
    window.context_menu.zone = RedactorWindow::ContextZone::EDITOR;
    window.context_menu.leaf_id = leaf->id;
    return;
  }
}

auto RedactorWindow::Event(SDL_Event &event) -> SDL_AppResult
{
  // Scale mouse coordinates from window-logical to pixel space for HiDPI
  ScaleMouseEventToPixels(event, this->pixel_ratio);

  // Terminal mode: keys go to the shell, not to the editor's shortcuts
  // (Ctrl+W, Ctrl+S, F5... mean something to the programs running there).
  // Only the tab shortcuts are kept. Mouse events take the usual path.
  if (this->app->terminal_only &&
      (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP || event.type == SDL_EVENT_TEXT_INPUT)) {
    if (event.type == SDL_EVENT_KEY_DOWN && (event.key.mod & SDL_KMOD_CTRL)) {
      bool shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
      size_t count = this->terminals.size();
      if (shift && event.key.key == SDLK_T) {
        this->CreateTerminal();
        return SDL_APP_CONTINUE;
      }
      if (shift && event.key.key == SDLK_W) {
        this->CloseTerminal(this->active_terminal_idx);  // Frame closes the window after the last one
        return SDL_APP_CONTINUE;
      }
      if (count > 0 && (event.key.key == SDLK_PAGEUP || event.key.key == SDLK_PAGEDOWN)) {
        size_t step = (event.key.key == SDLK_PAGEDOWN) ? 1 : count - 1;
        this->active_terminal_idx = (this->active_terminal_idx + step) % count;
        this->terminal_ui = this->terminals[this->active_terminal_idx].get();
        return SDL_APP_CONTINUE;
      }
    }
    // Not GetActiveTerminal(): with the last tab just closed it would open a new one.
    if (!this->terminals.empty()) {
      TerminalUI *term = this->GetActiveTerminal();
      term->is_focused = true;
      term->Event(event);
    }
    return SDL_APP_CONTINUE;
  }

  // Keybinding capture for settings or keybindings view
  bool waiting = this->settings_view.waiting_for_key || this->keybindings_view.waiting_for_key;
  if (waiting && event.type == SDL_EVENT_KEY_DOWN) {
    // A chord like Ctrl+B delivers a key-down for Ctrl alone first; ignore
    // bare modifier presses and keep waiting for the actual key.
    switch (event.key.key) {
    case SDLK_LCTRL: case SDLK_RCTRL:
    case SDLK_LSHIFT: case SDLK_RSHIFT:
    case SDLK_LALT: case SDLK_RALT:
    case SDLK_LGUI: case SDLK_RGUI:
      return SDL_APP_CONTINUE;
    default:
      break;
    }

    std::string cmd_id = this->keybindings_view.waiting_for_key 
      ? this->keybindings_view.editing_command_id 
      : this->settings_view.editing_command_id;

    if (event.key.key == SDLK_ESCAPE) {
      this->settings_view.waiting_for_key = false;
      this->settings_view.editing_command_id.clear();
      this->keybindings_view.waiting_for_key = false;
      this->keybindings_view.editing_command_id.clear();
    } else {
      std::string shortcut = BuildShortcutString(event.key);
      if (!cmd_id.empty()) {
        this->app->config.keybindings[cmd_id] = shortcut;
        this->app->config.Save(Paths::ConfigFile());
      }
      this->settings_view.waiting_for_key = false;
      this->settings_view.editing_command_id.clear();
      this->keybindings_view.waiting_for_key = false;
      this->keybindings_view.editing_command_id.clear();
    }
    return SDL_APP_CONTINUE;
  }

  // Cancel tab drag on Escape
  if ((this->tab_drag.dragging || this->tab_drag.pending) &&
      event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
    if (this->tab_drag.dragging) {
      SDL_CaptureMouse(false);
    }
    this->tab_drag = {};
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
    RequestCloseWindow(*this);
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_QUIT) {
    RequestCloseWindow(*this);
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_WINDOW_RESIZED) {
    this->pixel_ratio = SDL_GetWindowPixelDensity(this->sdl_window);
    if (this->pixel_ratio <= 0.0f) this->pixel_ratio = 1.0f;
    this->scale = this->app->config.ui_scale * this->pixel_ratio;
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

    auto &tree_drag = this->file_tree_drag;
    if (!tree_drag.drag_path.empty()) {
      if (!(event.motion.state & SDL_BUTTON_LMASK)) {
        tree_drag = {};  // released outside the window, where we got no button-up
      } else if (!tree_drag.is_dragging) {
        F32 dx = mx - tree_drag.start_x, dy = my - tree_drag.start_y;
        if (dx*dx + dy*dy > 25.0f) tree_drag.is_dragging = true;
      }
    }

    // Handle active drag
    if (this->layout.dragging_sidebar) {
      auto [output_w, output_h] = this->GetOutputSize();
  if (this->gfx.target_w != output_w || this->gfx.target_h != output_h) {
    this->gfx.Resize();
  }
      F32 new_width = mx / this->scale;
      F32 max_width = (output_w / this->scale) * MAX_FRACTION;
      F32 min_width = (output_w / this->scale) * MIN_FRACTION;
      if (new_width < min_width * 0.5f) {
        // Dragged below half of minimum -> will hide on release
        this->layout.sidebar_width = min_width * 0.5f;
      } else {
        this->layout.sidebar_width = Math::Clamp(new_width, min_width, max_width);
      }
      SDL_SetCursor(this->cursor_ew_resize);
    } else if (this->layout.dragging_terminal) {
      auto [output_w, output_h] = this->GetOutputSize();
  if (this->gfx.target_w != output_w || this->gfx.target_h != output_h) {
    this->gfx.Resize();
  }
      F32 new_height = (output_h - my) / this->scale;
      F32 max_height = (output_h / this->scale) * MAX_FRACTION;
      F32 min_height = (output_h / this->scale) * MIN_FRACTION;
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
          new_ratio = (mx - node->computed_rect.x) / node->computed_rect.w;
          SDL_SetCursor(this->cursor_ew_resize);
        } else if (node->split == DockSplitDirection::VERTICAL && node->computed_rect.h > 0) {
          new_ratio = (my - node->computed_rect.y) / node->computed_rect.h;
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
      // Checking only the *active* pane's editor->rect meant the I-beam
      // cursor only ever showed up over whichever pane was last clicked
      // — hovering text in any other visible split just showed the
      // default arrow. Use whichever pane is actually under the mouse.
      DockNode *hover_leaf = this->dock.FindLeafAt(mx, my);
      Editor *hover_editor = hover_leaf ? this->app->editor_controller.GetEditorAt(hover_leaf->editor_index) : nullptr;
      bool on_editor = hover_editor
        && mx >= hover_editor->rect.x && mx <= hover_editor->rect.x + hover_editor->rect.w
        && my >= hover_editor->rect.y && my <= hover_editor->rect.y + hover_editor->rect.h
        && !on_minimap;
      bool on_terminal = this->layout.show_term
        && mx >= this->layout.terminal_left_x && mx <= this->layout.terminal_right_x
        && my >= this->layout.terminal_edge_y && my <= this->layout.terminal_bottom_y;

      bool on_fold_chevron = false;
      if (on_editor) {
        I32 fold_line = 0;
        if (hover_editor->HitTestFoldColumn(this->res.pack, mx, my, &fold_line)) {
          for (const auto &fr : hover_editor->fold_ranges) {
            if (fr.start_line == fold_line) { on_fold_chevron = true; break; }
          }
        }
      }

      bool wants_pointer = false;
      if (this->focus.hovered_element_hash != 0) {
        FocusElement *hovered = this->focus.Get(this->focus.hovered_element_hash);
        if (hovered && hovered->pointer_cursor) {
          wants_pointer = true;
        }
      }

      auto dock_hit = this->dock.FindDividerAt(mx, my, DRAG_ZONE * this->pixel_ratio);

      if (wants_pointer || on_fold_chevron || (this->action_menu.open && this->action_menu.hovered) || (this->file_switcher.open && this->file_switcher.hovered) || (this->symbol_picker.open && this->symbol_picker.hovered)) {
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
    F32 wx = event.wheel.x;
    F32 wy = event.wheel.y;
    if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
      wx = -wx;
      wy = -wy;
    }
    this->focus.EventMouseMove((int)event.wheel.mouse_x, (int)event.wheel.mouse_y);
    this->focus.EventMouseWheel(wy, wx);
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
    this->search_view.query_input.focused = false;
    this->search_view.path_input.focused = false;
    this->sqlite_view.path_input.focused = false;
    this->sqlite_view.table_filter_input.focused = false;
    if (!this->agent_view.KeepsPromptFocus(this->focus.hovered_element_hash)) {
      this->agent_view.prompt_input.focused = false;
    }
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
    // Dragging up from the status bar (visible whenever the terminal is
    // hidden) reveals the terminal panel, mirroring on_terminal_edge's
    // resize gesture for the already-open case.
    bool on_hidden_terminal_edge = !this->layout.show_term
      && this->layout.status_bar_top_y > 0
      && my >= this->layout.status_bar_top_y - DRAG_ZONE
      && my <= this->layout.status_bar_top_y + DRAG_ZONE;

    auto dock_div = this->dock.FindDividerAt(mx, my, DRAG_ZONE * this->pixel_ratio);
    if (dock_div) {
      this->layout.dragging_dock_divider = true;
      this->layout.dock_drag_node_id = dock_div->node_id;
    } else if (on_sidebar_edge) {
      this->layout.dragging_sidebar = true;
    } else if (on_terminal_edge) {
      this->layout.dragging_terminal = true;
    } else if (on_hidden_terminal_edge) {
      if (this->terminals.empty()) {
        this->CreateTerminal();
      }
      this->layout.show_term = true;
      this->layout.terminal_height = DRAG_ZONE;
      this->layout.dragging_terminal = true;
    } else {
      // Clicking anywhere in a pane — its content, not just its tab bar
      // (tab clicks already activate their leaf via DockTree::SelectTab)
      // — makes it the active pane. Previously nothing did this: only
      // clicking a tab, splitting, closing a leaf, or the pane-nav
      // keyboard shortcuts ever changed active_leaf_id, so clicking
      // straight into an unfocused split's editor never gave it focus.
      DockNode *clicked_leaf = this->dock.FindLeafAt(mx, my);
      if (clicked_leaf && clicked_leaf->id != this->dock.active_leaf_id) {
        this->dock.active_leaf_id = clicked_leaf->id;
      }
      this->focus.EventMouseDown(event.button.clicks);
    }
  }

  if (event.type == SDL_EVENT_DROP_FILE) {
    if (event.drop.data) {
#ifdef REDACTOR_WEB
      // SDL writes dropped files to a scratch dir in MEMFS, which isn't
      // persisted. Copy the file into the open project (the IndexedDB-backed
      // /workspace, see misc/shell_web.html) so edits survive a reload.
      std::string dropped = ImportDroppedFile(GetProjectRoot(*this), event.drop.data);
      if (this->file_tree.has_value()) this->file_tree->Refresh();
      OpenFile(*this, dropped);
#else
      OpenFile(*this, event.drop.data);
#endif
    }
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
    // Tab drag resolution — must run before EventMouseUp
    if (this->tab_drag.dragging) {
      SDL_CaptureMouse(false);

      // Within-window reorder only; cancel if mouse is outside
      auto [out_w, out_h] = this->GetOutputSize();
      F32 mx = (F32)this->focus.mouse_x;
      F32 my = (F32)this->focus.mouse_y;

      if (mx >= 0 && mx < out_w && my >= 0 && my < out_h) {
        if (this->tab_drag.drop_leaf_id != 0 && this->tab_drag.drop_split_dir != DockSplitDirection::NONE) {
          // Remove the dragged tab from its source leaf BEFORE splitting.
          // Split() moves the drop target leaf's *entire* current tabs
          // vector into one of its two new children — when the drop
          // target is the same leaf the tab is being dragged from (the
          // common gesture: dragging one of a pane's own tabs to that
          // same pane's edge), removing it afterward instead operated on
          // a node that Split() had already turned into a non-leaf split
          // container with its tabs cleared, so the erase silently
          // no-op'd and the dragged tab ended up in both the
          // already-relocated group and the freshly created leaf —
          // visibly duplicated.
          DockNode *old_leaf = this->dock.FindNode(this->tab_drag.source_leaf_id);
          if (old_leaf && this->tab_drag.source_position >= 0 && this->tab_drag.source_position < (int)old_leaf->tabs.size()) {
            old_leaf->tabs.erase(old_leaf->tabs.begin() + this->tab_drag.source_position);
            if (old_leaf->tabs.empty()) old_leaf->editor_index = -1;
            else {
              old_leaf->active_tab_index = std::min(old_leaf->active_tab_index, old_leaf->tabs.size() - 1);
              old_leaf->editor_index = old_leaf->tabs[old_leaf->active_tab_index];
            }
          }

          this->dock.Split(this->tab_drag.drop_leaf_id, this->tab_drag.drop_split_dir, 0.5f, this->tab_drag.drop_split_first);

          // Set the dragged tab as the active editor in the new active leaf
          DockNode *new_leaf = this->dock.GetActiveLeaf();
          if (new_leaf) {
            new_leaf->tabs.push_back(this->tab_drag.editor_index);
            new_leaf->active_tab_index = new_leaf->tabs.size() - 1;
            new_leaf->editor_index = this->tab_drag.editor_index;
          }

          // If the drag was cross-pane (old_leaf != the leaf just split)
          // and that was old_leaf's last tab, it's still a leaf — just an
          // empty one — and needs closing, same as ReorderTab's cross-leaf
          // case. IsLeaf() naturally excludes the same-pane-split case,
          // where old_leaf became the split container itself.
          if (old_leaf && old_leaf->IsLeaf() && old_leaf->tabs.empty() && this->dock.LeafCount() > 1) {
            this->pending_close_leaves.push_back(old_leaf->id);
          }
        } else {
          // drop_zones holds every pane's tab-bar zones mixed into one
          // vector (each PutPaneTabBar call appends to it). Scoping to
          // the leaf actually under the cursor first — instead of
          // scanning the whole mixed list by x-coordinate alone — is
          // what makes dropping onto a specific pane's tab bar actually
          // land there instead of wherever an unrelated pane's zone
          // happened to have a bigger center_x.
          DockNode *drop_leaf = this->dock.FindLeafAt(mx, my);
          uint64_t target_leaf_id = drop_leaf ? drop_leaf->id : this->tab_drag.source_leaf_id;

          std::vector<int> zone_idx_here;
          for (int z = 0; z < (int)this->tab_drag.drop_zones.size(); z++) {
            if (this->tab_drag.drop_zones[z].leaf_id == target_leaf_id) zone_idx_here.push_back(z);
          }

          int drop_pos = (int)zone_idx_here.size();
          for (int zi = 0; zi < (int)zone_idx_here.size(); zi++) {
            if (mx < this->tab_drag.drop_zones[zone_idx_here[zi]].center_x) {
              drop_pos = zi;
              break;
            }
          }
          ReorderTab(*this, this->tab_drag.source_leaf_id, this->tab_drag.source_position, target_leaf_id, drop_pos);
        }
      }
      // Otherwise: mouse outside window — cancel (tab stays in place)

      this->tab_drag = {};
    }
    if (this->tab_drag.pending) {
      this->tab_drag = {};
    }

    if (this->layout.dragging_sidebar) {
      auto [output_w, output_h] = this->GetOutputSize();
  if (this->gfx.target_w != output_w || this->gfx.target_h != output_h) {
    this->gfx.Resize();
  }
      F32 min_width = (output_w / this->scale) * MIN_FRACTION;
      if (this->layout.sidebar_width < min_width) {
        this->layout.show_sidebar_panel = false;
        this->layout.sidebar_width = 400;
      }
      this->layout.dragging_sidebar = false;
      SDL_SetCursor(this->cursor_default);
    } else if (this->layout.dragging_terminal) {
      auto [output_w, output_h] = this->GetOutputSize();
  if (this->gfx.target_w != output_w || this->gfx.target_h != output_h) {
    this->gfx.Resize();
  }
      F32 min_height = (output_h / this->scale) * MIN_FRACTION;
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

    if (!this->file_tree_drag.drag_path.empty()) {
      FileTreeDragState drag = std::move(this->file_tree_drag);
      this->file_tree_drag = {};
      if (!drag.is_dragging) {
        ClickFileTreeItem(*this, drag.drag_path);
      } else if (!drag.drop_target.empty()) {
        MoveFileTreeItem(*this, drag.drag_path, drag.drop_target);
      }
    }
  }

  // Closed once the next frame has handled the click (PutContextMenu): a
  // quick click's release can arrive before the frame that runs the item.
  if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
    this->context_menu.closing = this->context_menu.open;
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_RIGHT) {
    // The text area is found by position here; file tree rows and tabs match
    // target_hash while the UI is built (PutFileTree, PutPaneTabBar). If
    // nothing claims the click, PutContextMenu shows no menu.
    this->context_menu = {};
    this->context_menu.open = true;
    this->context_menu.pos = Vector2f{event.button.x, event.button.y};
    this->context_menu.target_hash = this->focus.GetImmediateHoverHash({event.button.x, event.button.y});
    TargetEditorAt(*this, event.button.x, event.button.y);
  }

  // Double-clicking empty titlebar space toggles fullscreen, matching the
  // native-titlebar convention most window managers already support.
  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT && event.button.clicks == 2) {
    U64 hover_hash = this->focus.GetImmediateHoverHash({event.button.x, event.button.y});
    if (hover_hash == this->titlebar_hash) {
      bool is_fullscreen = (SDL_GetWindowFlags(this->sdl_window) & SDL_WINDOW_FULLSCREEN) != 0;
      SDL_SetWindowFullscreen(this->sdl_window, !is_fullscreen);
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_EQUALS && event.key.mod & SDL_KMOD_CTRL) {
    this->scale += 0.1;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_MINUS && event.key.mod & SDL_KMOD_CTRL) {
    this->scale -= 0.1;
  }

  CommandContext cmd_ctx{*this};

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_S && event.key.mod & SDL_KMOD_CTRL) {
    this->app->commands.Execute("workbench.action.saveFile", cmd_ctx);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_N && event.key.mod & SDL_KMOD_CTRL) {
    this->app->commands.Execute("workbench.action.newFile", cmd_ctx);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_O && event.key.mod & SDL_KMOD_CTRL && !(event.key.mod & SDL_KMOD_SHIFT)) {
    this->app->commands.Execute("workbench.action.openFile", cmd_ctx);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_W && event.key.mod & SDL_KMOD_CTRL) {
    this->app->commands.Execute("workbench.action.closeTab", cmd_ctx);
  }

  // Debugger Shortcuts
  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F5) {
    if (event.key.mod & SDL_KMOD_CTRL && event.key.mod & SDL_KMOD_SHIFT) {
      this->app->commands.Execute("workbench.action.debug.restart", cmd_ctx);
    } else if (event.key.mod & SDL_KMOD_SHIFT) {
      this->app->commands.Execute("workbench.action.debug.stop", cmd_ctx);
    } else {
      this->app->commands.Execute("workbench.action.debug.start", cmd_ctx);
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F9) {
    this->app->commands.Execute("workbench.action.debug.toggleBreakpoint", cmd_ctx);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F10) {
    this->app->commands.Execute("workbench.action.debug.stepOver", cmd_ctx);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F11) {
    if (event.key.mod & SDL_KMOD_SHIFT) {
      this->app->commands.Execute("workbench.action.debug.stepOut", cmd_ctx);
    } else {
      this->app->commands.Execute("workbench.action.debug.stepInto", cmd_ctx);
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_D && (event.key.mod & SDL_KMOD_CTRL) && (event.key.mod & SDL_KMOD_SHIFT)) {
    this->app->commands.Execute("workbench.action.debug.openSidebar", cmd_ctx);
  }

  // Merge Conflict Shortcuts
  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F7) {
    if (event.key.mod & SDL_KMOD_SHIFT) {
      this->app->commands.Execute("merge.previousConflict", cmd_ctx);
    } else {
      this->app->commands.Execute("merge.nextConflict", cmd_ctx);
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.mod & SDL_KMOD_CTRL) && (event.key.mod & SDL_KMOD_ALT)) {
    if (event.key.key == SDLK_1) {
      this->app->commands.Execute("merge.acceptCurrent", cmd_ctx);
    } else if (event.key.key == SDLK_2) {
      this->app->commands.Execute("merge.acceptIncoming", cmd_ctx);
    } else if (event.key.key == SDLK_3) {
      this->app->commands.Execute("merge.acceptBoth", cmd_ctx);
    }
  }

  // SQLite Shortcuts
  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) && (event.key.mod & SDL_KMOD_CTRL)) {
    if (this->sqlite_view.IsConnected()) {
      this->app->commands.Execute("workbench.action.sqlite.executeQuery", cmd_ctx);
      return SDL_APP_CONTINUE;
    }
  }

  // AI Shortcuts
  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_I && (event.key.mod & SDL_KMOD_CTRL)) {
    this->app->commands.Execute("editor.action.aiEdit", cmd_ctx);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_RIGHT && (event.key.mod & SDL_KMOD_ALT)) {
    this->app->commands.Execute("editor.action.acceptGhostWord", cmd_ctx);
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
          this->ai_edit.request_id = this->app->llm_service.RequestEdit(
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

#ifndef REDACTOR_WEB
  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_Q && event.key.mod & SDL_KMOD_CTRL) {
    RequestCloseWindow(*this);
    return SDL_APP_CONTINUE;
  }
#endif

  if (HandlePopupEvent(event)) return SDL_APP_CONTINUE;
  if (HandleActionMenuEvent(event)) return SDL_APP_CONTINUE;
  if (HandleFileSwitcherEvent(event)) return SDL_APP_CONTINUE;
  if (HandleSymbolPickerEvent(event)) return SDL_APP_CONTINUE;

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_P && (event.key.mod & SDL_KMOD_CTRL)) {
    if (event.key.mod & SDL_KMOD_SHIFT) {
      this->action_menu.open = !this->action_menu.open;
      if (this->action_menu.open) {
        this->file_switcher.open = false;
        this->symbol_picker.open = false;
        this->action_menu.selected = 0;
        this->action_menu.execute = false;
        this->action_menu.search.buf.clear(); this->action_menu.search.cursor = 0;
        this->action_menu.search.focused = true;
      }
    } else {
      this->file_switcher.open = !this->file_switcher.open;
      if (this->file_switcher.open) {
        this->action_menu.open = false;
        this->symbol_picker.open = false;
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

  // Ctrl+Shift+O / Ctrl+T (Cmd on macOS): Go to Symbol in Editor / Workspace.
  // Left to the terminal while it has focus, where Ctrl+T is the shell's
  // transpose-chars.
  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) &&
      !(event.key.mod & SDL_KMOD_ALT) &&
      !(this->layout.show_term && this->terminal_ui && this->terminal_ui->is_focused)) {
    bool shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
    const char *cmd_id = nullptr;
    if (shift && event.key.key == SDLK_O) cmd_id = "workbench.action.gotoSymbol";
    if (!shift && event.key.key == SDLK_T) cmd_id = "workbench.action.showAllSymbols";
    if (cmd_id) {
      CommandContext ctx{*this};
      this->app->commands.Execute(cmd_id, ctx);
      return SDL_APP_CONTINUE;
    }
  }

  // Tab navigation - cycle through this window's open tabs
  if (event.type == SDL_EVENT_KEY_DOWN && (event.key.key == SDLK_PAGEDOWN || event.key.key == SDLK_TAB) && (event.key.mod & SDL_KMOD_CTRL)) {
    DockNode *leaf = this->dock.GetActiveLeaf();
    if (leaf && !leaf->tabs.empty()) {
      int pos = leaf->active_tab_index;
      int count = (int)leaf->tabs.size();
      if (event.key.mod & SDL_KMOD_SHIFT) {
        pos = (pos > 0) ? pos - 1 : count - 1;
      } else {
        pos = (pos + 1) % count;
      }
      this->dock.SelectTab(leaf->id, pos);
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_M && event.key.mod & SDL_KMOD_CTRL) {
    this->minimap.show = !this->minimap.show;
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_HOME && (event.key.mod & SDL_KMOD_CTRL)) {
    auto *editor = this->GetEditor();
    if (editor) {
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
      this->FocusTerminal(this->CreateTerminal());
      return SDL_APP_CONTINUE;
    }
    if (event.key.key == SDLK_W && this->layout.show_term && this->terminal_ui && this->terminal_ui->is_focused) {
      this->CloseTerminal(this->active_terminal_idx);
      return SDL_APP_CONTINUE;
    }
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F && (event.key.mod & SDL_KMOD_CTRL) && (event.key.mod & SDL_KMOD_SHIFT)) {
    this->layout.show_sidebar = true;
    this->layout.show_sidebar_panel = true;
    this->sidebar_view = SidebarViewKind::SEARCH;
    this->search_view.query_input.focused = true;
    this->search_view.path_input.focused = false;
    if (this->search_view.path_input.buf.empty()) {
      this->search_view.path_input.buf = GetProjectRoot(*this);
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
        this->app->dap.console_output.push_back("> " + expr);
        if (this->app->dap.state == DapSessionState::PAUSED) {
          this->app->dap.EvaluateExpression(expr, [this](const std::string &result) {
            this->app->dap.console_output.push_back("= " + result);
          });
        } else {
          this->app->dap.console_output.push_back("[DAP] Cannot evaluate: debugger is not paused.");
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

  // Route events to DAP debug-target input when focused
  if (this->dap_target_input.focused) {
    if (event.type == SDL_EVENT_KEY_DOWN && (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER || event.key.key == SDLK_ESCAPE)) {
      this->dap_target_input.focused = false;
      if (this->GetEditor()) this->GetEditor()->is_focused = true;
      return SDL_APP_CONTINUE;
    }
    if (this->dap_target_input.HandleEvent(event)) {
      this->app->dap.cpp_debug_target = this->dap_target_input.buf;
      this->app->crash_recovery.SetSessionState("dap.cpp_target", this->dap_target_input.buf);
      return SDL_APP_CONTINUE;
    }
  }

  // Route events to the Agent panel's prompt when focused
  if (this->agent_view.HandleEvent(*this, event)) {
    return SDL_APP_CONTINUE;
  }

  // Route events to search input when focused
  if (this->search_view.query_input.focused) {
    if (this->search_view.query_input.HandleEvent(event)) {
      if (this->search_view.path_input.buf.empty()) {
        Buffer *buf = this->GetEditor() ? &this->GetEditor()->buffer : nullptr;
        if (buf) this->search_view.SearchInBuffer(*buf);
      }
      return SDL_APP_CONTINUE;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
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
          this->search_view.query_input.focused = false;
          if (!result.file.empty()) {
            TryOpenFile(*this, result.file);
          }
          Editor *editor = this->GetEditor();
          if (editor) {
            int line0 = result.line - 1;
            editor->cursor_a = {line0, result.column};
            editor->cursor_b = {line0, result.column + (int)this->search_view.query_input.buf.size()};
            editor->CenterScrollToCursor();
            editor->Focus();
          }
        } else {
          if (this->search_view.kind == SearchKind::SEMANTIC) {
            this->search_view.ExecuteSemantic(this->app->llm_service.retriever);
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
        this->search_view.query_input.focused = false;
        this->search_view.path_input.focused = true;
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_ESCAPE) {
        this->search_view.query_input.focused = false;
        return SDL_APP_CONTINUE;
      }
    }
  }

  // Route events to search path input when focused
  if (this->search_view.path_input.focused) {
    if (this->search_view.path_input.HandleEvent(event)) {
      return SDL_APP_CONTINUE;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_RETURN) {
        Buffer *buf = nullptr;
        if (this->GetEditor()) {
          buf = &this->GetEditor()->buffer;
        }
        this->search_view.Execute(buf);
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_TAB) {
        this->search_view.path_input.focused = false;
        this->search_view.query_input.focused = true;
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_ESCAPE) {
        this->search_view.path_input.focused = false;
        return SDL_APP_CONTINUE;
      }
    }
  }

  // Route events to sqlite path input when focused
  if (this->sqlite_view.path_input.focused) {
    if (this->sqlite_view.path_input.HandleEvent(event)) {
      return SDL_APP_CONTINUE;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_RETURN) {
        this->sqlite_view.Connect(this->sqlite_view.path_input.buf);
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_TAB) {
        this->sqlite_view.path_input.focused = false;
        if (this->sqlite_view.IsConnected()) {
          this->sqlite_view.table_filter_input.focused = true;
        }
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_ESCAPE) {
        this->sqlite_view.path_input.focused = false;
        return SDL_APP_CONTINUE;
      }
    }
  }

  // Route events to sqlite table filter input when focused
  if (this->sqlite_view.table_filter_input.focused) {
    if (this->sqlite_view.table_filter_input.HandleEvent(event)) {
      return SDL_APP_CONTINUE;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_TAB) {
        this->sqlite_view.table_filter_input.focused = false;
        this->sqlite_view.path_input.focused = true;
        return SDL_APP_CONTINUE;
      }
      if (event.key.key == SDLK_ESCAPE) {
        this->sqlite_view.table_filter_input.focused = false;
        return SDL_APP_CONTINUE;
      }
    }
  }

  // Route events to git commit input when focused
  if (this->git.commit_input_active) {
    if (this->git.commit_buf.HandleEvent(event)) {
      return SDL_APP_CONTINUE;
    }
  }

  // Minimap click/drag handling
  bool minimap_handled = false;

  if (this->GetEditor() && this->minimap.show && this->minimap.rect.w > 0) {
    auto *mm_editor = this->GetEditor();

    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
        event.button.button == SDL_BUTTON_LEFT) {
      SDL_FPoint mp = {event.button.x, event.button.y};

      if (SDL_PointInRectFloat(&mp, &this->minimap.rect)) {
        this->minimap.dragging = true;

        F32 line_height =
          TTF_GetFontSize(this->res.pack.GetFont("font.code")) * 1.5f;
        F32 content_height =
          line_height * mm_editor->buffer.lines.size();

        mm_editor->target_scroll = MinimapMapClick(
          this->minimap.rect,
          event.button.y,
          mm_editor->buffer,
          content_height,
          mm_editor->rect.h
        );

        minimap_handled = true;
      }
    }

    if (event.type == SDL_EVENT_MOUSE_MOTION && this->minimap.dragging) {
      F32 line_height =
        TTF_GetFontSize(this->res.pack.GetFont("font.code")) * 1.5f;
      F32 content_height =
        line_height * mm_editor->buffer.lines.size();

      mm_editor->target_scroll = MinimapMapClick(
        this->minimap.rect,
        event.motion.y,
        mm_editor->buffer,
        content_height,
        mm_editor->rect.h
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
  // - minimap didn't consume it
  // - not dragging sidebar/terminal/dock divider/tab
  if (!minimap_handled &&
      !this->layout.dragging_sidebar &&
      !this->layout.dragging_terminal &&
      !this->layout.dragging_dock_divider &&
      !this->tab_drag.dragging &&
      !this->tab_drag.pending &&
      // A press in the file tree: otherwise the focused editor treats the
      // drag as a text selection.
      this->file_tree_drag.drag_path.empty() &&
      // Clicking a context menu item over the text would move the cursor
      // there before the item acts on it.
      !(this->context_menu.open && (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_MOTION))) {

    bool term_consumed = false;
    if (this->layout.show_term && this->GetActiveTerminal()) {
      term_consumed = this->GetActiveTerminal()->Event(event);
    }

    if (!term_consumed) {
      bool is_mouse_event = (event.type == SDL_EVENT_MOUSE_MOTION || 
                             event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || 
                             event.type == SDL_EVENT_MOUSE_BUTTON_UP || 
                             event.type == SDL_EVENT_MOUSE_WHEEL);
      if (is_mouse_event) {
        SDL_FPoint mp = {(F32)this->focus.mouse_x, (F32)this->focus.mouse_y};
        for (auto *leaf : this->dock.GetAllLeaves()) {
          if (leaf->editor_index >= 0) {
            auto *ed = this->app->editor_controller.GetEditorAt(leaf->editor_index);
            if (ed) {
              ed->is_hovered = SDL_PointInRectFloat(&mp, &ed->rect);
              if (ed->Event(event, this->res.pack)) {
                if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                  this->dock.active_leaf_id = leaf->id;
                }
                break;
              }
            }
          }
        }
      } else {
        if (this->GetEditor()) {
          this->GetEditor()->Event(event, this->res.pack);
        }
      }
    }

    if (this->GetEditor()) {
      auto *ed = this->GetEditor();
      if (ed->close_requested) {
        ed->close_requested = false;
        DockNode *leaf = this->dock.GetActiveLeaf();
        if (leaf && leaf->editor_index >= 0) CloseTab(*this, leaf->id, leaf->active_tab_index);
      } else if (ed->split_requested == 1) {
        ed->split_requested = 0;
        auto *leaf = this->dock.FindNode(this->dock.active_leaf_id);
        if (leaf) leaf->editor_index = (int)this->dock.GetActiveLeaf()->editor_index;
        this->dock.Split(this->dock.active_leaf_id, DockSplitDirection::HORIZONTAL);
      } else if (ed->split_requested == 2) {
        ed->split_requested = 0;
        auto *leaf = this->dock.FindNode(this->dock.active_leaf_id);
        if (leaf) leaf->editor_index = (int)this->dock.GetActiveLeaf()->editor_index;
        this->dock.Split(this->dock.active_leaf_id, DockSplitDirection::VERTICAL);
      } else if (!ed->open_file_requested.empty()) {
        std::string path = ed->open_file_requested;
        ed->open_file_requested.clear();
        TryOpenFile(*this, path);
      }
    }
  }

  return SDL_APP_CONTINUE;
}

void RedactorWindow::ApplyWorkspaceEdit(const LspWorkspaceEdit &ws_edit)
{
  for (const auto &[path, edits] : ws_edit.changes) {
    if (edits.empty()) continue;

    bool applied_to_open = false;
    for (size_t i = 0; i < this->app->editor_controller.editors.size(); i++) {
      auto *ed = this->app->editor_controller.editors[i].get();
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

auto RedactorWindow::Frame() -> SDL_AppResult
{
  Doctor::ProfileScope _profile("Frame");
  
  if (!this->pending_close_leaves.empty()) {
    for (uint64_t leaf_id : this->pending_close_leaves) {
      this->dock.CloseLeaf(leaf_id);
    }
    this->pending_close_leaves.clear();
  }

  // Terminal mode closes a tab when its shell exits (instead of offering a
  // restart), and the window with the last one.
  if (this->app->terminal_only) {
    for (size_t i = this->terminals.size(); i-- > 0;) {
      if (this->terminals[i]->m_tty.HasExited(nullptr)) this->CloseTerminal(i);
    }
    if (this->terminals.empty()) {
      RequestCloseWindow(*this);
    } else {
      this->layout.show_term = true;
      this->terminal_ui->is_focused = true;
    }
  }

  s_tooltip_regs.clear();
  // Ensure editor creation during this frame uses this window's ResourcePack
  this->app->editor_controller.SetResources(this->res.pack);
  this->app->job_pool.ProcessMainThreadCallbacks();
  this->app->dap.Update();
  FlushOpenFileQueue(*this);
  this->app->lsp_service->Update();
  this->UpdateSymbolPicker();

  if (auto *ed = this->GetEditor()) {
    if (auto *lsp = ed->GetLSP()) {
      if (lsp->definition.has_value() && lsp->definition->available) {
        auto def = *lsp->definition;
        lsp->definition = std::nullopt;
        if (!def.path.empty()) {
          this->PushNavLocation();
          TryOpenFile(*this, def.path);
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
          this->search_view.query_input.buf = "References";
          this->search_view.query_input.cursor = this->search_view.query_input.buf.size();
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
            SearchResult search_result;
            search_result.file = ref.path;
            search_result.line = (int)ref.line + 1;
            search_result.column = (int)ref.column;
            search_result.text = line_snippet;
            this->search_view.results.push_back(search_result);
          }
          this->search_view.selected_result = 0;
          this->sidebar_view = SidebarViewKind::SEARCH;
          this->layout.show_sidebar = true;
          this->layout.show_sidebar_panel = true;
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

  CloseFinishedReviews(*this->app);
  if (this->app->agent) {
    this->app->agent->Update();
  }
  if (this->app->claude_bridge.running) {
    this->app->claude_bridge.Update();
    ClaudeSelectionInfo sel = GetClaudeSelectionInfo(*this);
    if (sel.has_file) {
      this->app->claude_bridge.NotifySelectionChanged(sel.file, sel.start_line, sel.start_col,
                                                  sel.end_line, sel.end_col, sel.text);
    }
  }

  Uint64 now = SDL_GetTicks();
  if (now - this->app->last_autosave_time > 5000) {
    this->app->crash_recovery.SaveDirtyBuffers(this->app->editor_controller);
    this->app->last_autosave_time = now;
  }

  auto [output_w, output_h] = this->GetOutputSize();
  if (this->gfx.target_w != output_w || this->gfx.target_h != output_h) {
    this->gfx.Resize();
  }

  // The UI is built in fixed base units, so measure with the layout fonts (size
  // 20). Switching phases, rather than resizing one font back and forth, keeps
  // each font's glyph cache intact from frame to frame.
  this->res.pack.SetFontPhase(FontPhase::LAYOUT);

  this->focus.Clear();

  UiBuilder ui = UiBuilder::BeginRoot(&this->focus, &this->res.pack, output_w/this->scale, output_h/this->scale);
    ui.BeginScreen();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    if (!this->app->embed) {
      ui.SetPadding(1, 1);
      ui.SetBorder(0x444444FF);
    }
    ui.BeginColumn();
      ui.SetColor(this->app->hl.GetOr(this->app->hl.Map("ui.background"), {0x333333FF}).color);
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

      if (this->app->embed) {
        PutEditorArea(*this, ui);
      } else if (this->app->terminal_only) {
        PutTerminalArea(*this, ui);
      } else {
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
      }
    ui.End();

    PutCompletions(*this, ui);
    PutContextMenu(*this, ui);
    PutPopups(*this, ui);
    PutActionMenu(*this, ui);
    PutFileSwitcher(*this, ui);
    PutSymbolPicker(*this, ui);
    PutLspModals(*this, ui);
    PutAiEditModal(*this, ui);
    PutPluginModal(*this, ui);
    PutTabDragOverlay(*this, ui);
    PutTooltips(*this, ui);

    ui.End();
  ui.End();

  this->focus.clicked_element_hash = 0;
  RenderFrame(*this, ui);

  if (this->app->quit) {
    this->app->quit = false;
    RequestCloseWindow(*this);
  }

  if (this->GetEditor()) {
    // is_focused only ever gets set true (via AckFocus, once a focus
    // request lands) — nothing clears it on an editor that stops being
    // the active one, so it stuck at true forever once an editor had
    // been focused at all. Invisible with a single pane on screen at a
    // time; with splits, it meant every pane you'd ever visited kept
    // showing a live blinking cursor even after switching away.
    DockNode *active_leaf = this->dock.GetActiveLeaf();
    for (DockNode *leaf : this->dock.GetAllLeaves()) {
      if (leaf == active_leaf) continue;
      if (Editor *other = this->app->editor_controller.GetEditorAt(leaf->editor_index)) {
        other->is_focused = false;
      }
    }
    this->GetEditor()->AckFocus();
  }

  ProcessCommands(*this);

  return SDL_APP_CONTINUE;
}

auto RedactorWindow::GetEditor() -> Editor*
{
  DockNode *leaf = this->dock.GetActiveLeaf();
  if (!leaf) return nullptr;
  if (leaf->editor_index < 0) return nullptr;
  return this->app->editor_controller.GetEditorAt(leaf->editor_index);
}

OutputSize RedactorWindow::GetOutputSize() const
{
  int w = 0, h = 0;
  SDL_GetRenderOutputSize(this->sdl_renderer, &w, &h);
  return {w, h};
}

void RedactorWindow::RefreshGitInfo(const std::string &repo_root, bool force, bool refresh_baselines)
{
  Uint64 now = SDL_GetTicks();
  if (!force && repo_root == this->git.last_repo_root && (now - this->git.last_refresh_time < 2000)) {
    return;
  }
  if (repo_root != this->git.last_repo_root) {
    this->git.commit_display_limit = 15;
    this->git.history_ref.clear();
  }
  this->git.info = GitService::GetRepoInfo(repo_root, this->git.history_ref);
  if (!this->git.history_ref.empty() || this->git.commit_display_limit > 15) {
    this->git.info.recent_commits = GitService::GetCommits(repo_root, this->git.commit_display_limit, this->git.history_ref);
  }
  this->git.last_refresh_time = now;
  this->git.last_repo_root = repo_root;
  if (refresh_baselines) {
    for (auto &ed : this->app->editor_controller.editors) {
      if (ed) ed->RefreshGitBaseline();
    }
  }
}

TerminalUI* RedactorWindow::GetActiveTerminal()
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

void RedactorWindow::FocusTerminal(TerminalUI *term)
{
  if (!term) return;
  this->layout.show_term = true;
  term->is_focused = true;
  term->focus_requested = true;
  if (Editor *ed = this->GetEditor()) ed->is_focused = false;
  this->search_view.query_input.focused = false;
  this->search_view.path_input.focused = false;
  this->sqlite_view.path_input.focused = false;
  this->sqlite_view.table_filter_input.focused = false;
  this->agent_view.prompt_input.focused = false;
  this->git.commit_input_active = false;
  this->search.buf.focused = false;
  this->search.replace_buf.focused = false;
}

TerminalUI* RedactorWindow::CreateTerminal(const std::string &dir)
{
  TermColorscheme term_colorscheme = {};
  auto term_colorscheme_result = this->app->config.GetTermColorscheme();
  if (std::holds_alternative<TermColorscheme>(term_colorscheme_result)) {
    term_colorscheme = std::get<TermColorscheme>(term_colorscheme_result);
  }
  std::string cwd = !dir.empty() ? dir : this->app->terminal_dir.empty() ? GetProjectRoot(*this) : this->app->terminal_dir;
  auto term = std::make_unique<TerminalUI>(this->app->config.terminal_cmd, term_colorscheme, cwd);
  term->title = "Terminal " + std::to_string(this->terminals.size() + 1);
  this->terminals.push_back(std::move(term));
  this->active_terminal_idx = this->terminals.size() - 1;
  this->terminal_ui = this->terminals[this->active_terminal_idx].get();
  return this->terminal_ui;
}

void RedactorWindow::CloseTerminal(size_t index)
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

// Moves the terminal tab at `from` to position `to`, shifting the tabs in
// between; the active terminal stays active wherever it ends up.
void RedactorWindow::MoveTerminal(size_t from, size_t to)
{
  if (from >= this->terminals.size() || to >= this->terminals.size() || from == to) return;
  TerminalUI *active = this->terminals[this->active_terminal_idx].get();
  auto first = this->terminals.begin();
  if (from < to) {
    std::rotate(first + from, first + from + 1, first + to + 1);
  } else {
    std::rotate(first + to, first + from, first + from + 1);
  }
  for (size_t i = 0; i < this->terminals.size(); i++) {
    if (this->terminals[i].get() == active) this->active_terminal_idx = i;
  }
}

void RedactorWindow::PushNavLocation()
{
  auto *ed = this->GetEditor();
  if (!ed || ed->is_home || ed->is_settings || ed->is_keybindings || ed->file_target.filename.empty()) return;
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

void RedactorWindow::NavigateBack()
{
  if (nav_back_stack.empty()) return;
  auto *cur_ed = this->GetEditor();
  if (cur_ed && !cur_ed->is_home && !cur_ed->is_settings && !cur_ed->is_keybindings && !cur_ed->file_target.filename.empty()) {
    nav_forward_stack.push_back({
      .path = cur_ed->file_target.filename,
      .cursor = cur_ed->cursor_a
    });
  }
  NavLocation target = nav_back_stack.back();
  nav_back_stack.pop_back();

  TryOpenFile(*this, target.path);
  if (auto *ed = this->GetEditor()) {
    ed->cursor_a = target.cursor;
    ed->cursor_b = target.cursor;
    ed->CenterScrollToCursor();
  }
}

void RedactorWindow::NavigateForward()
{
  if (nav_forward_stack.empty()) return;
  auto *cur_ed = this->GetEditor();
  if (cur_ed && !cur_ed->is_home && !cur_ed->is_settings && !cur_ed->is_keybindings && !cur_ed->file_target.filename.empty()) {
    nav_back_stack.push_back({
      .path = cur_ed->file_target.filename,
      .cursor = cur_ed->cursor_a
    });
  }
  NavLocation target = nav_forward_stack.back();
  nav_forward_stack.pop_back();

  TryOpenFile(*this, target.path);
  if (auto *ed = this->GetEditor()) {
    ed->cursor_a = target.cursor;
    ed->cursor_b = target.cursor;
    ed->CenterScrollToCursor();
  }
}

bool RedactorWindow::HandleActionMenuEvent(SDL_Event &event)
{
  if (this->action_menu.open) {
    if (this->action_menu.search.HandleEvent(event)) {
      this->action_menu.selected = 0;
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->action_menu.open = false;
        return true;
      } else if (event.key.key == SDLK_DOWN) {
        if (this->action_menu.selected + 1 < this->action_menu.item_count) {
          this->action_menu.selected++;
        }
        return true;
      } else if (event.key.key == SDLK_UP) {
        if (this->action_menu.selected > 0) {
          this->action_menu.selected--;
        }
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        this->action_menu.execute = true;
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::IsPopupOpen() const
{
  return this->unsaved.changes || !this->error_view.errors.empty() || this->file_ops.remove_open;
}

bool RedactorWindow::HandlePopupEvent(SDL_Event &event)
{
  if (!this->IsPopupOpen()) return false;

  if (event.type == SDL_EVENT_KEY_DOWN) {
    if (event.key.key == SDLK_LEFT || event.key.key == SDLK_UP) {
      this->popup_nav.selected--;
      return true;
    }
    if (event.key.key == SDLK_RIGHT || event.key.key == SDLK_DOWN || event.key.key == SDLK_TAB) {
      this->popup_nav.selected++;
      return true;
    }
    if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
      this->popup_nav.confirm_pressed = true;
      return true;
    }
    if (event.key.key == SDLK_ESCAPE) {
      this->popup_nav.cancel_pressed = true;
      return true;
    }
  }
  return false;
}

bool RedactorWindow::HandleFileSwitcherEvent(SDL_Event &event)
{
  if (this->file_switcher.open) {
    if (this->file_switcher.search.HandleEvent(event)) {
      this->file_switcher.selected = 0;
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_switcher.open = false;
        return true;
      } else if (event.key.key == SDLK_DOWN) {
        if (this->file_switcher.selected + 1 < this->file_switcher.item_count) {
          this->file_switcher.selected++;
        }
        return true;
      } else if (event.key.key == SDLK_UP) {
        if (this->file_switcher.selected > 0) {
          this->file_switcher.selected--;
        }
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        this->file_switcher.execute = true;
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleSymbolPickerEvent(SDL_Event &event)
{
  auto &picker = this->symbol_picker;
  if (picker.open) {
    if (picker.search.HandleEvent(event)) {
      picker.selected = 0;
      picker.query_changed_ticks = SDL_GetTicks();
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        picker.open = false;
        return true;
      } else if (event.key.key == SDLK_DOWN) {
        if (picker.selected + 1 < picker.item_count) {
          picker.selected++;
        }
        return true;
      } else if (event.key.key == SDLK_UP) {
        if (picker.selected > 0) {
          picker.selected--;
        }
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        picker.execute = true;
        return true;
      }
    }
  }
  return false;
}

// The language server the symbol picker asks: the one for the file it was
// opened on. Workspace search without such a file falls back to any server
// already running, since workspace/symbol isn't about one file.
static LspClient *SymbolPickerClient(RedactorWindow &window)
{
  auto &picker = window.symbol_picker;
  if (!picker.source_path.empty()) {
    if (LspClient *lsp = window.app->lsp_service->GetClient(picker.source_path)) return lsp;
  }
  if (picker.workspace && !window.app->lsp_service->_clients.empty()) {
    return window.app->lsp_service->_clients.begin()->second.get();
  }
  return nullptr;
}

void RedactorWindow::OpenSymbolPicker(bool workspace)
{
  auto &picker = this->symbol_picker;
  this->action_menu.open = false;
  this->file_switcher.open = false;

  picker.open = true;
  picker.workspace = workspace;
  picker.selected = 0;
  picker.execute = false;
  picker.search.buf.clear();
  picker.search.cursor = 0;
  picker.search.focused = true;
  picker.symbols.clear();
  picker.sent_query.clear();
  picker.loading = false;

  auto *ed = this->GetEditor();
  picker.source_path = (ed && ed->file_target.is_file) ? ed->file_target.filename : "";

  LspClient *lsp = SymbolPickerClient(*this);
  picker.has_server = lsp != nullptr;
  if (!lsp) return;

  if (workspace) {
    lsp->SendReqWorkspaceSymbol({.query = ""});
  } else {
    lsp->SendReqDocumentSymbol({.text_document_uri = picker.source_path});
  }
  picker.loading = true;
}

// Called each frame after the LSP service has pumped its messages: takes
// the picker's results and, for workspace search, re-queries once the
// user has stopped typing for QUERY_DEBOUNCE_MS.
void RedactorWindow::UpdateSymbolPicker()
{
  auto &picker = this->symbol_picker;
  if (picker.pending_jump) {
    LspSymbol symbol = std::move(*picker.pending_jump);
    picker.pending_jump.reset();
    this->GoToSymbol(symbol);
  }
  if (!picker.open || !picker.has_server) return;
  LspClient *lsp = SymbolPickerClient(*this);
  if (!lsp) return;

  if (picker.workspace) {
    if (lsp->workspace_symbols_available) {
      lsp->workspace_symbols_available = false;
      picker.symbols = std::move(lsp->workspace_symbols);
      lsp->workspace_symbols.clear();
      picker.loading = false;
    }
    if (picker.search.buf != picker.sent_query &&
        SDL_GetTicks() - picker.query_changed_ticks >= SymbolPickerState::QUERY_DEBOUNCE_MS) {
      picker.sent_query = picker.search.buf;
      lsp->SendReqWorkspaceSymbol({.query = picker.sent_query});
      picker.loading = true;
    }
  } else if (lsp->document_symbols_available && lsp->document_symbols_path == picker.source_path) {
    lsp->document_symbols_available = false;
    picker.symbols = std::move(lsp->document_symbols);
    lsp->document_symbols.clear();
    picker.loading = false;
  }
}

void RedactorWindow::GoToSymbol(const LspSymbol &symbol)
{
  if (symbol.path.empty()) return;
  this->PushNavLocation();
  auto *ed = this->GetEditor();
  if (!ed || ed->file_target.filename != symbol.path) {
    TryOpenFile(*this, symbol.path);
    ed = this->GetEditor();
  }
  if (!ed) return;

  int line = (int)symbol.line;
  int last_line = (int)ed->buffer.lines.size() - 1;
  if (line > last_line) line = last_line;
  if (line < 0) line = 0;
  ed->cursor_a = { line, (int)symbol.column };
  ed->cursor_b = ed->cursor_a;
  ed->CenterScrollToCursor();
}

bool RedactorWindow::HandleFilePickerEvent(SDL_Event &event)
{
  if (this->file_picker.mode != FilePickerMode::NONE) {
    if (this->file_picker.path_input.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_picker.mode = FilePickerMode::NONE;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->file_picker.path_input.buf.empty()) {
          std::string typed = this->file_picker.path_input.buf;
          std::filesystem::path p = std::filesystem::path(this->file_picker.current_dir) / typed;
          if (FS::IsDir(p.string())) {
            this->file_picker.current_dir = p.string();
            this->file_picker.path_input.buf.clear();
            this->file_picker.path_input.cursor = 0;
          } else if (FS::IsDir(typed)) {
            this->file_picker.current_dir = typed;
            this->file_picker.path_input.buf.clear();
            this->file_picker.path_input.cursor = 0;
          } else {
            OpenFile(*this, p.string());
            this->file_picker.mode = FilePickerMode::NONE;
          }
        } else if (this->file_picker.mode == FilePickerMode::OPEN_FOLDER) {
          OpenFile(*this, this->file_picker.current_dir);
          this->file_picker.mode = FilePickerMode::NONE;
        }
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleSearchEvent(SDL_Event &event)
{
  if (this->search.show) {
    if (this->search.buf.focused && this->search.buf.HandleEvent(event)) {
      this->UpdateSearchMatches();
      return true;
    }
    if (this->search.replace_buf.focused && this->search.replace_buf.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->search.show = false;
        this->search.buf.focused = false;
        this->search.replace_buf.focused = false;
        this->search.replace_mode = false;
        return true;
      } else if (event.key.key == SDLK_TAB) {
        if (this->search.replace_mode) {
          if (this->search.buf.focused) {
            this->search.buf.focused = false;
            this->search.replace_buf.focused = true;
          } else {
            this->search.replace_buf.focused = false;
            this->search.buf.focused = true;
          }
          return true;
        }
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->search.replace_buf.focused) {
          if (event.key.mod & SDL_KMOD_ALT) {
            this->ReplaceAllMatches();
          } else {
            this->ReplaceCurrentMatch();
          }
        } else {
          if (event.key.mod & SDL_KMOD_SHIFT) {
            this->SearchPrevMatch();
          } else {
            this->SearchNextMatch();
          }
        }
        return true;
      } else if (event.key.key == SDLK_F3) {
        if (event.key.mod & SDL_KMOD_SHIFT) {
          this->SearchPrevMatch();
        } else {
          this->SearchNextMatch();
        }
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleGitCommitEvent(SDL_Event &event)
{
  if (this->git.commit_input_active) {
    if (this->git.commit_buf.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->git.commit_input_active = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->git.commit_buf.buf.empty() && !this->git.info.repo_root.empty()) {
          bool ok = GitService::Commit(this->git.info.repo_root, this->git.commit_buf.buf.c_str());
          if (ok) {
            this->git.commit_buf.buf.clear();
            this->git.commit_buf.cursor = 0;
            this->git.commit_input_active = false;
          } else {
            this->error_view.Error("Git commit failed", "Could not create commit. Check staged files.");
          }
          this->RefreshGitInfo(this->git.info.repo_root, true, true);
        }
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleFileRenameEvent(SDL_Event &event)
{
  if (this->file_ops.rename_open) {
    if (this->file_ops.rename_input.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_ops.rename_open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->file_ops.rename_input.buf.empty()) {
          std::string dir = std::filesystem::path(this->file_ops.rename_target).parent_path().string();
          std::string new_path = dir + "/" + this->file_ops.rename_input.buf;
          std::error_code ec;
          if (new_path == this->file_ops.rename_target) {
            // unchanged
          } else if (std::filesystem::exists(new_path, ec)) {
            // rename() would silently replace it
            this->error_view.Error("Rename failed", this->file_ops.rename_input.buf + " already exists");
          } else {
            std::filesystem::rename(this->file_ops.rename_target, new_path, ec);
            if (ec) {
              this->error_view.Error("Rename failed", ec.message());
            } else {
              RetargetEditors(*this->app, this->file_ops.rename_target, new_path);
            }
          }
          if (this->file_tree.has_value()) this->file_tree->Refresh();
        }
        this->file_ops.rename_open = false;
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleFileCreateEvent(SDL_Event &event)
{
  if (this->file_ops.create_open) {
    if (this->file_ops.create_input.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_ops.create_open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->file_ops.create_input.buf.empty()) {
          std::string new_path = this->file_ops.create_target_dir + "/" + this->file_ops.create_input.buf;
          if (FS::WriteRawFile(new_path, {})) {
            OpenFile(*this, new_path);
          } else {
            this->error_view.Error("File creation failed", "Could not create " + new_path);
          }
          if (this->file_tree.has_value()) this->file_tree->Refresh();
        }
        this->file_ops.create_open = false;
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleLspRenameEvent(SDL_Event &event)
{
  if (this->lsp_rename.open) {
    if (this->lsp_rename.new_name_input.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->lsp_rename.open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->lsp_rename.new_name_input.buf.empty()) {
          if (auto *ed = this->GetEditor()) {
            ed->RequestRename(this->lsp_rename.new_name_input.buf);
          }
        }
        this->lsp_rename.open = false;
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleLspCodeActionsEvent(SDL_Event &event)
{
  if (this->lsp_code_actions.open) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->lsp_code_actions.open = false;
        return true;
      }
      int count = (int)this->lsp_code_actions.actions.size();
      if (count > 0) {
        if (event.key.key == SDLK_DOWN) {
          this->lsp_code_actions.selected = (this->lsp_code_actions.selected + 1) % count;
          return true;
        } else if (event.key.key == SDLK_UP) {
          this->lsp_code_actions.selected = (this->lsp_code_actions.selected - 1 + count) % count;
          return true;
        } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
          if (this->lsp_code_actions.selected >= 0 && this->lsp_code_actions.selected < count) {
            auto &action = this->lsp_code_actions.actions[this->lsp_code_actions.selected];
            if (action.edit.has_value()) {
              this->ApplyWorkspaceEdit(*action.edit);
            }
          }
          this->lsp_code_actions.open = false;
          return true;
        }
      }
    }
  }
  return false;
}

ClaudeSelectionInfo GetClaudeSelectionInfo(RedactorWindow &window)
{
  ClaudeSelectionInfo info;
  auto *ed = window.GetEditor();
  if (!ed || ed->is_home || ed->is_settings || ed->is_keybindings || ed->review) return info;
  if (ed->file_target.filename.empty()) return info;

  info.has_file = true;
  info.file = ed->file_target.filename;

  BufferCurs from = ed->cursor_b;
  BufferCurs to = ed->cursor_a;
  if (from > to) std::swap(from, to);

  info.start_line = from.line;
  info.start_col = from.column;
  info.end_line = to.line;
  info.end_col = to.column;

  if (from != to) {
    info.text = ed->buffer.GetRange({from, to});
  }

  return info;
}
