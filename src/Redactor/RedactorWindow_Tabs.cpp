#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Redactor_Views.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/FS.hpp"
#include "TextEngine/Diff.hpp"
#include "TextEngine/DiffVis.hpp"
#include "SDL3/SDL_dialog.h"
#include <filesystem>
#include <algorithm>
#include <fstream>
#include <cstring>

namespace {
  struct SaveFileContext
  {
    I64 tab_id;
    CmdBuf &cmd_buf;
  };
}

void EnsureEditorInTabs(RedactorWindow &window, int editor_index)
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

void ReorderTab(RedactorWindow &window, uint64_t from_leaf_id, int from_pos, uint64_t to_leaf_id, int to_pos)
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

std::string GetProjectRoot(RedactorWindow &window)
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

void OpenDiffEditor(RedactorWindow &window, Buffer buf,
                    std::vector<TextLine> segments,
                    const std::string &filename,
                    bool is_file)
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

  auto ed = Box<Editor>::Make(*window.app->lsp_service, window.app->hl,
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

void OpenDiskDiff(RedactorWindow &window, Editor &editor)
{
  if (!editor.file_target.is_file || editor.file_target.filename.empty()) return;
  auto disk_content = FS::ReadRawFileString(editor.file_target.filename);
  if (!disk_content.has_value()) return;
  std::string current_content = editor.buffer.GetRange(editor.buffer.GetWholeRange());
  std::string diff_str = DiffComputeUnified(*disk_content, current_content,
    editor.file_target.filename + " (disk)",
    editor.file_target.filename + " (working)");
  if (diff_str.empty()) {
    window.error_view.Error("Diff", "No differences found between buffer and disk file.");
    return;
  }
  try {
    auto diff = DiffParse(diff_str);
    auto [buf, ds] = DiffVisualize(diff);
    OpenDiffEditor(window, std::move(buf), std::move(ds), editor.file_target.filename);
  } catch (const std::exception &e) {
    window.error_view.Error("Diff Error", e.what());
  }
}

void OpenDiffFromText(RedactorWindow &window, const std::string &diff, const std::string &name)
{
  try {
    auto parsed = DiffParse(diff);
    auto [buf, ds] = DiffVisualize(parsed);
    OpenDiffEditor(window, std::move(buf), std::move(ds), name, false);
  } catch (...) {
    auto [buf, ds] = DiffVisualizeRaw(diff);
    OpenDiffEditor(window, std::move(buf), std::move(ds), name, false);
  }
}

void OpenFile(RedactorWindow &window, std::string_view file)
{
  window.open_file_que.Send({(U8*)file.data(), file.size()});
}

void OpenFileCallback(void *userdata, const char *const *filelist, int /*filter*/)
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
  // SDL calls this once per dialog, cancelled or not: take the context back.
  Box<SaveFileContext> ctx((SaveFileContext*)userdata);
  if (!ctx) return;

  if (!filelist || !filelist[0]) {
    return;
  }

  const char *fname = filelist[0];
  ctx->cmd_buf.PutCmd("editor:save");
  ctx->cmd_buf.PutInt(ctx->tab_id);
  ctx->cmd_buf.PutStr(fname);
}

// Find the first dirty tab in this window, or -1 if none
int FindFirstDirtyTab(RedactorWindow &window)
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
void RequestCloseWindow(RedactorWindow &window)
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

void OpenEmptyFile(RedactorWindow &window)
{
  window.open_file_que.Send({});
}

void SaveFileDialog(RedactorWindow &window)
{
#ifndef REDACTOR_WEB
  DockNode *leaf = window.dock.GetActiveLeaf();
  IZ tab_id = (leaf && leaf->editor_index >= 0) ? leaf->editor_index : -1;
  SaveFileContext *ctx = Box<SaveFileContext>::Make(tab_id, window.cmd_buf).Release();
  SDL_ShowSaveFileDialog(SaveFileCallback, ctx, window.sdl_window, NULL, 0, NULL);
#endif
}

void AskSaveOverwrite(RedactorWindow &window, Editor &editor)
{
  window.save_conflict = &editor;
  window.popup_nav.selected = 2; // Cancel: an accidental Enter overwrites nothing
}

void SaveFile(RedactorWindow &window)
{
  Editor *editor = window.GetEditor();
  if (editor && editor->SaveWouldOverwrite()) {
    AskSaveOverwrite(window, *editor);
    return;
  }
  SaveEditorNow(window);
}

void SaveEditorNow(RedactorWindow &window)
{
  if (window.GetEditor()) {
    if (!window.GetEditor()->SaveFormatted()) {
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

static bool IsSqliteDatabaseFile(std::string_view fname)
{
  if (fname.empty()) return false;
  std::string path_str(fname);
  std::filesystem::path p(path_str);
  std::string ext = p.extension().string();
  for (char &c : ext) c = (char)std::tolower((unsigned char)c);
  if (ext == ".db" || ext == ".sqlite" || ext == ".sqlite3") {
    return true;
  }
  std::error_code ec;
  if (std::filesystem::is_regular_file(p, ec)) {
    std::ifstream file(path_str, std::ios::binary);
    if (file.is_open()) {
      char header[16] = {};
      file.read(header, 16);
      if (file.gcount() == 16 && std::memcmp(header, "SQLite format 3\0", 16) == 0) {
        return true;
      }
    }
  }
  return false;
}

void TryOpenFile(RedactorWindow &window, std::string_view fname)
{
  if (!fname.empty() && IsSqliteDatabaseFile(fname)) {
    window.layout.show_sidebar = true;
    window.layout.show_sidebar_panel = true;
    window.sidebar_view = SidebarViewKind::SQLITE;
    window.sqlite_view.Connect(std::string(fname));
    for (size_t i = 0; i < window.app->editor_controller.editors.size(); i++) {
      auto &ed = window.app->editor_controller.editors[i];
      if (ed->is_sql_scratch) {
        ed->Focus();
        EnsureEditorInTabs(window, (int)i);
        return;
      }
    }
    window.sqlite_view.OpenNewQueryTab(window);
    return;
  }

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
    // The insert scrolled to its end; show the top, where the cursor is.
    ed->target_scroll = 0;
    ed->target_scroll_x = 0;
  }
}

// After the file tree was (re)read: watch the folders it now has.
void WatchFileTree(RedactorWindow &window)
{
  std::vector<std::string> dirs;
  if (window.file_tree.has_value()) {
    for (const FileTree::Node &node : window.file_tree->nodes) {
      if (node.is_directory) dirs.push_back(node.path.string());
    }
  }
  window.file_watcher.SetDirs(dirs);
}

void FlushOpenFileQueue(RedactorWindow &window)
{
  MsgQue::Packet msg;
  while (window.open_file_que.Peek(msg)) {
    std::string_view fname((char*)msg.data(), msg.size());
    if (FS::IsDir(std::string(fname))) {
      Doctor::LogInfo("Root dir: %.*s\n", (int)fname.size(), fname.data());
      window.file_tree = FileTree(std::string(fname), window.app->config.editor.file_exclude);
      WatchFileTree(window);
      window.app->crash_recovery.Init(std::string(fname));
      window.app->session_storage.Init(std::string(fname));
      window.app->editor_controller.crash_recovery = &window.app->crash_recovery;
      window.app->dap.cpp_debug_target = window.app->crash_recovery.GetSessionState("dap.cpp_target").value_or("");
      window.dap_target_input.buf = window.app->dap.cpp_debug_target;
      window.dap_target_input.cursor = window.dap_target_input.buf.size();
      window.layout.show_sidebar = true;
      window.layout.show_sidebar_panel = true;
      if (!window.app->sqlite_mode) {
        window.sidebar_view = SidebarViewKind::FILE_TREE;
      }
      std::error_code ec;
      std::string abs_dir = std::filesystem::absolute(fname, ec).lexically_normal().string();
      window.OpenTerminalsInFolder(abs_dir);
    } else {
      TryOpenFile(window, fname);
    }
  }
}

// Close editor at index i and adjust all windows' dock trees
void ForceCloseTab(RedactorWindow &window, IZ i)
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

void OpenEditorTab(RedactorWindow &window, Box<Editor> editor)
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
void ForceCloseTabInstance(RedactorWindow &window, uint64_t leaf_id, size_t tab_position)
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
void CloseTab(RedactorWindow &window, uint64_t leaf_id, size_t tab_position)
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

// After a file or folder moved from `from` to `to` (a move or a rename),
// points any open editor on it, or on a file inside a moved folder, at the
// new location, so saving doesn't recreate the file where it used to be.
void RetargetEditors(RedactorApp &app, const std::string &from, const std::string &to)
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
void MoveFileTreeItem(RedactorWindow &window, const std::string &src, const std::string &dst_dir)
{
  if (!window.file_tree.has_value()) return;
  FileTree::OpResult moved = FileTree::Move(src, dst_dir);
  if (!moved.error.empty()) {
    window.error_view.Error("Move failed", moved.error);
    return;
  }
  RetargetEditors(*window.app, src, moved.path);
  window.app->FilesChanged();
}

// A right-click in a pane's text area (the EDITOR zone): that pane becomes the
// active one, and the cursor moves to the click unless it landed inside the
// selection, so Copy still copies the selection and the line actions apply to
// the clicked line.
void TargetEditorAt(RedactorWindow &window, uint64_t leaf_id, F32 x, F32 y)
{
  DockNode *leaf = window.dock.FindNode(leaf_id);
  if (!leaf) return;
  Editor *ed = window.app->editor_controller.GetEditorAt(leaf->editor_index);
  if (!ed || ed->IsSpecialTab()) return;
  window.dock.active_leaf_id = leaf->id;
  if (ed->table_view) {
    // The window keeps this press from the editors while the menu is open, so
    // the table selects what was clicked here; its text cursor stays.
    ed->table_view->SelectForMenu(*ed, {x, y});
    return;
  }
  BufferCurs at = ed->CursorAt(window.res.pack, x, y);
  BufferCurs lo = std::min(ed->cursor_a, ed->cursor_b), hi = std::max(ed->cursor_a, ed->cursor_b);
  if (!ed->extra_cursors.empty() || at < lo || at > hi) {
    ed->extra_cursors.clear();
    ed->cursor_a = ed->cursor_b = at;
  }
}
