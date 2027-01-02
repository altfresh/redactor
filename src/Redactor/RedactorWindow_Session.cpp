#include "TerminalTab.hpp"
#include <algorithm>
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Basics/Math.hpp"
#include "Redactor/SessionStorage.hpp"
#include <chrono>
#include <unordered_map>

void RedactorWindow::PushNavLocation()
{
  auto *ed = this->GetEditor();
  if (!ed || ed->IsSpecialTab() || ed->file_target.filename.empty()) return;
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
  if (cur_ed && !cur_ed->IsSpecialTab() && !cur_ed->file_target.filename.empty()) {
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
  if (cur_ed && !cur_ed->IsSpecialTab() && !cur_ed->file_target.filename.empty()) {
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

void RedactorWindow::SetSidebarZoom(SidebarViewKind kind, F32 zoom)
{
  this->sidebar_zoom[kind] = Math::Clamp(zoom, 0.25f, 4.0f);
}

void RedactorWindow::SetUiScale(F32 ui_scale)
{
  // The range Settings offers; Settings and the Ctrl+ commands share it.
  F32 clamped = Math::Clamp(ui_scale, 0.5f, 3.0f);
  this->app->config.ui_scale = clamped;
  this->scale = clamped * this->pixel_ratio;
  this->app->SaveConfig();
}

F32 RedactorWindow::GetTargetZoom(std::string_view target)
{
  if (target == "editor") return this->font_scale;
  if (target == "terminal") return this->terminal_font_scale;
  if (target == "filetree" || target == "file_tree") return this->GetSidebarZoom(SidebarViewKind::FILE_TREE);
  if (target == "git") return this->GetSidebarZoom(SidebarViewKind::GIT);
  if (target == "search") return this->GetSidebarZoom(SidebarViewKind::SEARCH);
  if (target == "doctor") return this->GetSidebarZoom(SidebarViewKind::DOCTOR);
  if (target == "extensions") return this->GetSidebarZoom(SidebarViewKind::EXTENSIONS);
  if (target == "sqlite") return this->GetSidebarZoom(SidebarViewKind::SQLITE);
  if (target == "agent") return this->GetSidebarZoom(SidebarViewKind::AGENT);
  if (target == "settings") return this->GetSidebarZoom(SidebarViewKind::SETTINGS);
  if (target == "outline") return this->GetSidebarZoom(SidebarViewKind::OUTLINE);
  if (target == "sidebar") return this->GetSidebarZoom(this->sidebar_view);
  if (target == "global" || target == "window") return this->app->config.ui_scale;
  if (target.empty() || target == "active") {
    if (this->TerminalHasKeys()) return this->terminal_font_scale;
    return this->font_scale;
  }
  return 1.0f;
}

bool RedactorWindow::SetTargetZoom(std::string_view target, F32 factor)
{
  F32 clamped = Math::Clamp(factor, 0.25f, 4.0f);
  if (target == "editor") {
    this->font_scale = clamped;
    return true;
  }
  if (target == "terminal") {
    this->terminal_font_scale = clamped;
    return true;
  }
  if (target == "filetree" || target == "file_tree") {
    this->SetSidebarZoom(SidebarViewKind::FILE_TREE, clamped);
    return true;
  }
  if (target == "git") {
    this->SetSidebarZoom(SidebarViewKind::GIT, clamped);
    return true;
  }
  if (target == "search") {
    this->SetSidebarZoom(SidebarViewKind::SEARCH, clamped);
    return true;
  }
  if (target == "doctor") {
    this->SetSidebarZoom(SidebarViewKind::DOCTOR, clamped);
    return true;
  }
  if (target == "extensions") {
    this->SetSidebarZoom(SidebarViewKind::EXTENSIONS, clamped);
    return true;
  }
  if (target == "sqlite") {
    this->SetSidebarZoom(SidebarViewKind::SQLITE, clamped);
    return true;
  }
  if (target == "agent") {
    this->SetSidebarZoom(SidebarViewKind::AGENT, clamped);
    return true;
  }
  if (target == "settings") {
    this->SetSidebarZoom(SidebarViewKind::SETTINGS, clamped);
    return true;
  }
  if (target == "outline") {
    this->SetSidebarZoom(SidebarViewKind::OUTLINE, clamped);
    return true;
  }
  if (target == "sidebar") {
    this->SetSidebarZoom(this->sidebar_view, clamped);
    return true;
  }
  if (target == "global" || target == "window") {
    this->SetUiScale(clamped);
    return true;
  }
  if (target.empty() || target == "active") {
    if (this->TerminalHasKeys()) {
      this->terminal_font_scale = clamped;
    } else {
      this->font_scale = clamped;
    }
    return true;
  }
  return false;
}

bool RedactorWindow::ZoomInTarget(std::string_view target)
{
  return this->SetTargetZoom(target, this->GetTargetZoom(target) + 0.1f);
}

bool RedactorWindow::ZoomOutTarget(std::string_view target)
{
  return this->SetTargetZoom(target, this->GetTargetZoom(target) - 0.1f);
}

bool RedactorWindow::ZoomResetTarget(std::string_view target)
{
  return this->SetTargetZoom(target, 1.0f);
}

static void RecursiveCaptureDockNode(const DockNode *node, Sessions::DockNodeState &out_node,
                                     const std::unordered_map<int, int> &editor_idx_map) {
  if (!node) return;
  out_node.id = node->id;
  out_node.split = node->split;
  out_node.ratio = node->ratio;
  out_node.active_tab_index = node->active_tab_index;

  for (int old_idx : node->tabs) {
    auto it = editor_idx_map.find(old_idx);
    if (it != editor_idx_map.end()) {
      out_node.tabs.push_back(it->second);
    }
  }

  if (node->first) {
    Sessions::DockNodeState child1;
    RecursiveCaptureDockNode(node->first.get(), child1, editor_idx_map);
    out_node.children.push_back(std::move(child1));
  }
  if (node->second) {
    Sessions::DockNodeState child2;
    RecursiveCaptureDockNode(node->second.get(), child2, editor_idx_map);
    out_node.children.push_back(std::move(child2));
  }
}

static Box<DockNode> RecursiveRestoreDockNode(const Sessions::DockNodeState &state,
                                              const std::vector<int> &new_editor_indices,
                                              uint64_t &max_id) {
  auto node = Box<DockNode>::Make();
  node->id = state.id;
  if (node->id > max_id) max_id = node->id;
  node->split = state.split;
  node->ratio = state.ratio;
  node->active_tab_index = state.active_tab_index;

  for (int saved_ed_idx : state.tabs) {
    if (saved_ed_idx >= 0 && saved_ed_idx < (int)new_editor_indices.size()) {
      int actual_idx = new_editor_indices[saved_ed_idx];
      if (actual_idx >= 0) {
        node->tabs.push_back(actual_idx);
      }
    }
  }

  if (!node->tabs.empty()) {
    if (node->active_tab_index >= node->tabs.size()) {
      node->active_tab_index = 0;
    }
    node->editor_index = node->tabs[node->active_tab_index];
  } else {
    node->editor_index = -1;
  }

  if (state.children.size() >= 1) {
    node->first = RecursiveRestoreDockNode(state.children[0], new_editor_indices, max_id);
  }
  if (state.children.size() >= 2) {
    node->second = RecursiveRestoreDockNode(state.children[1], new_editor_indices, max_id);
  }

  return node;
}

Sessions::SessionData CaptureSession(RedactorWindow &window, const std::string &name)
{
  Sessions::SessionData data;
  auto now = std::chrono::duration_cast<std::chrono::seconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
  data.id = "session-" + std::to_string(now);
  data.created_at = now;
  data.updated_at = now;

  data.workspace_path = GetProjectRoot(window);
  data.name = name.empty() ? ("Session " + std::to_string(now)) : name;

  // Window layout
  data.show_sidebar = window.layout.show_sidebar;
  data.show_sidebar_panel = window.layout.show_sidebar_panel;
  data.show_term = window.layout.show_term;
  data.sidebar_width = window.layout.sidebar_width;
  data.terminal_height = window.layout.terminal_height;
  data.sidebar_view = window.sidebar_view;

  // Zoom
  data.font_scale = window.font_scale;
  data.terminal_font_scale = window.terminal_font_scale;
  data.sidebar_zoom = window.sidebar_zoom;

  // Terminals
  data.active_terminal_idx = window.active_terminal_idx;
  for (const auto &term_box : window.terminals) {
    if (term_box) {
      Sessions::TerminalState ts;
      ts.title = term_box->title;
      ts.cwd = data.workspace_path;
      data.terminals.push_back(std::move(ts));
    }
  }

  // Editors
  std::unordered_map<int, int> old_to_new_idx;
  int new_idx = 0;
  for (int i = 0; i < (int)window.app->editor_controller.editors.size(); i++) {
    auto &ed = window.app->editor_controller.editors[i];
    if (ed && ed->file_target.is_file && !ed->file_target.filename.empty() && !ed->IsSpecialTab()) {
      Sessions::EditorState es;
      es.filepath = ed->file_target.filename;
      es.cursor_line = ed->cursor_a.line;
      es.cursor_col = ed->cursor_a.column;
      es.scroll_y = ed->target_scroll;
      es.scroll_x = ed->target_scroll_x;
      es.is_table_view = ed->IsTableShown();
      es.bookmarks.assign(ed->bookmarks.begin(), ed->bookmarks.end());
      data.editors.push_back(std::move(es));
      old_to_new_idx[i] = new_idx++;
    }
  }

  // Dock Tree
  if (window.dock.root) {
    RecursiveCaptureDockNode(window.dock.root.get(), data.dock_root, old_to_new_idx);
  }
  data.active_leaf_id = window.dock.active_leaf_id;

  return data;
}

bool RestoreSession(RedactorWindow &window, const Sessions::SessionData &session)
{
  // 1. Layout & zoom
  window.layout.show_sidebar = session.show_sidebar;
  window.layout.show_sidebar_panel = session.show_sidebar_panel;
  window.layout.show_term = session.show_term;
  window.layout.sidebar_width = session.sidebar_width;
  window.layout.terminal_height = session.terminal_height;
  window.sidebar_view = session.sidebar_view;
  if (window.sidebar_view == SidebarViewKind::AGENT && !AgentEnabled(*window.app)) {
    window.sidebar_view = SidebarViewKind::FILE_TREE;
  }

  window.font_scale = session.font_scale;
  window.terminal_font_scale = session.terminal_font_scale;
  window.sidebar_zoom = session.sidebar_zoom;

  // 2. Open editors
  std::vector<int> new_editor_indices;
  for (const auto &es : session.editors) {
    int ed_index = -1;
    for (int i = 0; i < (int)window.app->editor_controller.editors.size(); i++) {
      auto &ed = window.app->editor_controller.editors[i];
      if (ed && ed->file_target.filename == es.filepath) {
        ed_index = i;
        break;
      }
    }

    if (ed_index == -1 && !es.filepath.empty()) {
      size_t count_before = window.app->editor_controller.editors.size();
      window.app->editor_controller.OpenPath(*window.app->lsp_service, window.app->hl, es.filepath);
      size_t count_after = window.app->editor_controller.editors.size();
      if (count_after > count_before) {
        ed_index = (int)(count_after - 1);
      }
    }

    if (ed_index >= 0 && ed_index < (int)window.app->editor_controller.editors.size()) {
      auto &ed = window.app->editor_controller.editors[ed_index];
      if (ed) {
        ed->cursor_a.line = es.cursor_line;
        ed->cursor_a.column = es.cursor_col;
        ed->cursor_b = ed->cursor_a;
        ed->target_scroll = es.scroll_y;
        ed->target_scroll_x = es.scroll_x;
        // As the file is now: lines it no longer has keep none.
        ed->bookmarks.clear();
        for (int line : es.bookmarks) {
          if (line >= 0 && line < (int)ed->buffer.lines.size()) ed->bookmarks.insert(line);
        }
      }
    }

    new_editor_indices.push_back(ed_index);
  }

  // Shells in panes aren't part of a session: the ones running now move to
  // the restored layout, rather than run on with no tab.
  std::vector<int> running;
  for (DockNode *leaf : window.dock.GetAllLeaves()) {
    for (int tab : leaf->tabs) {
      if (TerminalViewOf(window.app->editor_controller.GetEditorAt(tab))) running.push_back(tab);
    }
  }

  // 3. Rebuild DockTree
  uint64_t max_id = 1;
  if (!session.dock_root.children.empty() || !session.dock_root.tabs.empty()) {
    window.dock.root = RecursiveRestoreDockNode(session.dock_root, new_editor_indices, max_id);
    window.dock.next_id = max_id + 1;
    window.dock.active_leaf_id = session.active_leaf_id;
  } else if (!new_editor_indices.empty()) {
    window.dock = DockTree();
    for (int idx : new_editor_indices) {
      if (idx >= 0) {
        window.dock.AddTab(window.dock.root->id, idx);
      }
    }
  }

  DockNode *kept_in = window.dock.GetActiveLeaf();
  if (!kept_in) kept_in = window.dock.GetAllLeaves().front();
  for (int tab : running) {
    if (std::find(kept_in->tabs.begin(), kept_in->tabs.end(), tab) != kept_in->tabs.end()) continue;  // layout unchanged
    kept_in->tabs.push_back(tab);
    if (kept_in->editor_index < 0) {
      kept_in->editor_index = tab;
      kept_in->active_tab_index = kept_in->tabs.size() - 1;
    }
  }

  // 4. Terminals
  if (!session.terminals.empty() && window.terminals.empty()) {
    for (const auto &ts : session.terminals) {
      window.CreateTerminal(ts.cwd);
    }
    if (session.active_terminal_idx < window.terminals.size()) {
      window.active_terminal_idx = session.active_terminal_idx;
    }
  }

  return true;
}
