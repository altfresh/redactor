#pragma once
#include "Button.hpp"
#include "Redactor_Views.hpp"

#include "FileIcons.hpp"
#include "ContextMenu.hpp"
#include "ActionMenu.hpp"
#include "Popup.hpp"
#include "Terminal/TerminalUI.hpp"
#include "FileTree.hpp"
#include "DockTree.hpp"
#include <cmath>
#include <filesystem>
#include <string>
#include "Basics/Clipboard.hpp"

void ClickFileTreeItem(RedactorWindow &window, const std::string &path)
{
  if (!window.file_tree.has_value()) return;
  for (size_t i = 0; i < window.file_tree->nodes.size(); ++i) {
    if (window.file_tree->nodes[i].path.string() != path) continue;
    if (window.file_tree->nodes[i].is_directory) {
      if (!window.file_tree->nodes[i].is_open && !window.file_tree->nodes[i].children_populated) {
        window.file_tree->PopulateChildren((FileTree::ID)(i + 1));
        std::vector<std::string> dirs;
        for (const auto &n : window.file_tree->nodes) {
          if (n.is_directory) dirs.push_back(n.path.string());
        }
        window.file_watcher.SetDirs(dirs);
      }
      window.file_tree->nodes[i].is_open = !window.file_tree->nodes[i].is_open;
    } else {
      window.open_file_que.Send({(U8*)path.data(), path.size()});
    }
    return;
  }
}

void PutFileTree(RedactorWindow &window, UiBuilder &ui, FileTree &tree, FileTree::ID node_id)
{
  FileTree::Node *node_ptr = tree.GetNode(node_id);
  if (!node_ptr) return;

  std::string name = node_ptr->path.filename().string();
  std::string path = node_ptr->path.string();
  bool is_dir = node_ptr->is_directory;
  bool is_open = node_ptr->is_open;
  F32 ft_zoom = window.GetSidebarZoom(SidebarViewKind::FILE_TREE);

  bool is_dragged = (window.file_tree_drag.is_dragging && window.file_tree_drag.drag_path == path);
  bool is_drop_target = (window.file_tree_drag.is_dragging && window.file_tree_drag.shown_target == path);

  ui.BeginColumn();
  ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
  ui.BeginRow();
    ui.SetID(path);
    ui.SetPointerCursor();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(4.0f * ft_zoom, 1.5f * ft_zoom);
    ui.SetAlign(0.0f, 0.5f);

    window.RegisterContextZone({.zone = RedactorWindow::ContextZone::FILE_TREE, .hash = ui.current->hash, .exact = true, .target_path = path});

    if (is_drop_target) {
      ui.SetColor(0x2B4E7EFF); // Drop target highlight
    } else if (is_dragged) {
      ui.SetColor(0x555555AA);
    } else if (ui.IsHovered()) {
      ui.SetColor(0x444444FF);
    }

    // Dropping on a folder moves into it; dropping on a file moves next to it.
    if (ui.IsHovered() && window.file_tree_drag.is_dragging) {
      window.file_tree_drag.over_row = true;
      std::string target = is_dir ? path : std::filesystem::path(path).parent_path().string();
      if (FileTree::CanMove(window.file_tree_drag.drag_path, target)) {
        window.file_tree_drag.drop_target = target;
      }
    }

    const char *icon = is_open ? "img.icons.collapse" : "img.icons.expand";
    if (is_dir) {
      ui.MediaImage(icon, 12.0f * ft_zoom, 0xAAAAAAFF);
    }

    FileIconInfo file_icon = GetFileIcon(name, is_dir, is_open);
    ui.MediaImage(file_icon.icon_id, 12.0f * ft_zoom, file_icon.color);

    ui.BeginRow();
      ui.SetDims(ui.DimPx(4.5f * ft_zoom), ui.DimAuto());
    ui.End();

    // Only note the press here: RedactorWindow::Event decides on release
    // whether it was a click or a drag (see FileTreeDragState). A quick click
    // can be released before this frame is built, so it can't be a drag.
    bool still_held = (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0;
    if (ui.IsClicked() && !still_held) {
      ClickFileTreeItem(window, path);
    } else if (ui.IsClicked()) {
      window.file_tree_drag = {
        .drag_path = path,
        .drop_target = "",
        .shown_target = "",
        .is_dragging = false,
        .over_row = false,
        .start_x = (F32)window.focus.mouse_x,
        .start_y = (F32)window.focus.mouse_y,
      };
    }

    bool is_ignored = false;
    if (!window.git.last_repo_root.empty() && path.starts_with(window.git.last_repo_root)) {
      std::string rel_path = path.substr(window.git.last_repo_root.size());
      if (!rel_path.empty() && (rel_path[0] == '/' || rel_path[0] == '\\')) rel_path = rel_path.substr(1);
      for (const auto &st : window.git.info.status_files) {
        if (st.state == GitFileStatus::State::IGNORED) {
          if (rel_path == st.path || rel_path.starts_with(st.path + "/") || rel_path.starts_with(st.path + "\\")) {
            is_ignored = true;
            break;
          }
        }
      }
    }

    const char *font_id = window.res.pack.GetFont("font.filetree") ? "font.filetree" : "font.ui.small";
    if (is_ignored) {
      ui.MediaText(font_id, name, 0x666666FF);
    } else if (is_dir) {
      ui.MediaText(font_id, name, 0xFFFFFFFF);
    } else {
      ui.MediaText(font_id, name, 0xDDDDDDFF);
    }
  ui.End();

  // Re-fetch node after potential ClickFileTreeItem reallocations
  node_ptr = tree.GetNode(node_id);
  if (!node_ptr) {
    ui.End();
    return;
  }

  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(11.0f * ft_zoom, 0);
    if (node_ptr->is_open) {
      FileTree::ID child_id = node_ptr->first_child;
      while (child_id != 0) {
        FileTree::Node *child = tree.GetNode(child_id);
        if (!child) break;
        FileTree::ID next_child_id = child->next_sibling;
        PutFileTree(window, ui, tree, child_id);
        child_id = next_child_id;
      }
    }
  ui.End();
  ui.End();
}

void PutFileTree(RedactorWindow &window, UiBuilder &ui, FileTree &tree, FileTree::Node &node)
{
  FileTree::ID id = (FileTree::ID)(&node - tree.nodes.data() + 1);
  PutFileTree(window, ui, tree, id);
}

