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

static void OpenDiffWithFallback(RedactorWindow &window, const std::string &diff_str,
                                  const std::string &name, bool is_file)
{
  try {
    auto parsed = DiffParse(diff_str);
    auto [buf, ds] = DiffVisualize(parsed);
    OpenDiffEditor(window, std::move(buf), std::move(ds), name, is_file);
  } catch (...) {
    auto [buf, ds] = DiffVisualizeRaw(diff_str);
    OpenDiffEditor(window, std::move(buf), std::move(ds), name, is_file);
  }
}

// RedactorWindow overload for PutSidebar
void PutSidebar(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view)
{
  if (!window.layout.show_sidebar) {
    return;
  }

  // The side setting decides which side of the editor each part goes on.
  bool right_side = window.app->config.sidebar_side == "right";
  // The separator sits between the panel and the editor, and between the panel and the activity bar.
  Rgba separator_side_border = 0x444444FF;

  // Vertical activity bar — one icon per view, stacked top to bottom
  // instead of squeezed into the header row alongside the title.
  auto put_activity_bar = [&]() {
    ui.BeginColumn();
      ui.SetDims(ui.DimAuto(), ui.DimProp(1));
      ui.SetColor(0x2A2A2AFF);
      if (right_side) {
        ui.SetBorder(0, 0, separator_side_border, 0);
      } else {
        ui.SetBorder(0, 0, 0, separator_side_border);
      }
      ui.SetPadding(4, 6);

      struct SidebarButton { const char *icon; const char *id; SidebarViewKind kind; const char *tooltip; };
      static constexpr SidebarButton sidebar_buttons[] = {
        {"img.icons.file_tree",   "file_tree",    SidebarViewKind::FILE_TREE,   "File Tree"},
        {"img.icons.autocomplete","outline",      SidebarViewKind::OUTLINE,     "Outline"},
        {"img.icons.git",         "git_sidebar",  SidebarViewKind::GIT,         "Source Control"},
        {"img.icons.doctor",      "doctor",       SidebarViewKind::DOCTOR,      "Diagnostics"},
        {"img.icons.extensions",  "extensions",   SidebarViewKind::EXTENSIONS,  "Extensions"},
        {"img.icons.search",      "search",       SidebarViewKind::SEARCH,      "Search"},
        {"img.icons.sqlite",      "sqlite",       SidebarViewKind::SQLITE,      "SQLite"},
        {"img.icons.doctor",      "debugger_tab", SidebarViewKind::DEBUGGER,    "Debugger"},
        {"img.icons.info",        "agent",        SidebarViewKind::AGENT,       "Agent"},
        {"img.icons.git",         "pulls",        SidebarViewKind::PULLS,       "Pull Requests"},
      };
      for (auto &btn : sidebar_buttons) {
        if (btn.kind == SidebarViewKind::AGENT && !AgentEnabled(*window.app)) continue;
        // Views hidden in Settings get no icon.
        const auto &hidden = window.app->config.sidebar_hidden;
        if (std::find(hidden.begin(), hidden.end(), SidebarKindToString(btn.kind)) != hidden.end()) continue;
        bool is_active = (window.sidebar_view == btn.kind);
        if (PutIconButton(ui, btn.icon, 21, btn.id,
                          is_active && window.layout.show_sidebar_panel, btn.tooltip)) {
          if (is_active) {
            window.layout.show_sidebar_panel = !window.layout.show_sidebar_panel;
          } else {
            window.sidebar_view = btn.kind;
            window.layout.show_sidebar_panel = true;
          }
        }
        ui.InsertGap(0, 4);
      }
      // Plugin panels (see Ext/Extension.hpp), in key order
      for (auto &[key, panel] : window.app->ext_host.panels) {
        if (!window.app->ext_host.IsPluginEnabled(panel.plugin)) continue;
        bool is_active = (window.sidebar_view == SidebarViewKind::PLUGIN_PANEL && window.plugin_panel == key);
        if (PutIconButton(ui, "img.icons.extensions", 21, key.c_str(),
                          is_active && window.layout.show_sidebar_panel, panel.decl.title.c_str())) {
          if (is_active) {
            window.layout.show_sidebar_panel = !window.layout.show_sidebar_panel;
          } else {
            window.sidebar_view = SidebarViewKind::PLUGIN_PANEL;
            window.plugin_panel = key;
            window.layout.show_sidebar_panel = true;
          }
        }
        ui.InsertGap(0, 4);
      }

      // Push settings and terminal to the bottom of the activity bar
      ui.BeginColumn();
        ui.SetDims(ui.DimAuto(), ui.DimProp(1));
      ui.End();
      {
        bool is_settings_active = (window.sidebar_view == SidebarViewKind::SETTINGS);
        if (PutIconButton(ui, "img.icons.settings", 21, "settings",
                          is_settings_active && window.layout.show_sidebar_panel, "Settings")) {
          if (is_settings_active) {
            window.layout.show_sidebar_panel = !window.layout.show_sidebar_panel;
          } else {
            window.sidebar_view = SidebarViewKind::SETTINGS;
            window.layout.show_sidebar_panel = true;
          }
        }
        ui.InsertGap(0, 4);
      }
      if (PutIconButton(ui, "img.icons.term", 21, "termbtn", window.layout.show_term, "Toggle Terminal")) {
        window.layout.show_term = !window.layout.show_term;
        if (window.terminal_ui) {
          window.terminal_ui->is_focused = window.layout.show_term;
        }
        if (window.GetEditor()) {
          window.GetEditor()->is_focused = !window.layout.show_term;
        }
      }
    ui.End();
  };

  auto put_panel = [&]() {
    if (window.layout.show_sidebar_panel) {
      ui.BeginColumn();
        ui.SetDims(ui.DimPx(window.layout.sidebar_width), ui.DimProp(1));
        ui.SetID("sidebar_panel");
        ui.SetColor(0x333333FF);
        if (right_side) {
          ui.SetBorder(0, 0, separator_side_border, 0);
        } else {
          ui.SetBorder(0, 0, 0, separator_side_border);
        }

        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(6, 6);
          Rgba header_text_color = 0xFFFFFFFF;
          switch (view) {
          case SidebarViewKind::HOME:
            ui.MediaText("font.ui", "Home", header_text_color);
            break;
          case SidebarViewKind::FILE_TREE:
            ui.MediaText("font.ui", "File Tree", header_text_color);
            break;
          case SidebarViewKind::OUTLINE:
            ui.MediaText("font.ui", "Outline", header_text_color);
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
          case SidebarViewKind::SEARCH:
            ui.MediaText("font.ui", "Search", header_text_color);
            break;
          case SidebarViewKind::SQLITE:
            ui.MediaText("font.ui", "SQLite", header_text_color);
            break;
          case SidebarViewKind::DEBUGGER:
            ui.MediaText("font.ui", "Debugger", header_text_color);
            break;
          case SidebarViewKind::AGENT:
            ui.MediaText("font.ui", "Agent", header_text_color);
            break;
          case SidebarViewKind::PULLS:
            ui.MediaText("font.ui", "Pull Requests", header_text_color);
            break;
          case SidebarViewKind::SETTINGS:
            ui.MediaText("font.ui", "Settings", header_text_color);
            break;
          case SidebarViewKind::PLUGIN_PANEL: {
            auto it = window.app->ext_host.panels.find(window.plugin_panel);
            bool enabled = (it != window.app->ext_host.panels.end() && window.app->ext_host.IsPluginEnabled(it->second.plugin));
            ui.MediaText("font.ui", enabled ? it->second.decl.title : std::string("Plugin"), header_text_color);
            break;
          }
          }
          ui.SetBorder(0, 0x444444FF, 0, 0);
        ui.End();

        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          PutSidebarView(window, ui, view);
        ui.End();
      ui.End();
    }
  };

  ui.BeginRow();
    ui.SetDims(ui.DimAuto(), ui.DimProp(1));
    if (right_side) {
      put_panel();
      put_activity_bar();
    } else {
      put_activity_bar();
      put_panel();
    }
  ui.End();
}

// Helper button for sidebar views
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
    const char *btn_font = ui.res->GetFont("font.sidebar") ? "font.sidebar" : "font.ui";
    ui.MediaText(btn_font, label, 0xCCCCCCFF);
  ui.End();
  return clicked;
}

// RedactorWindow overload for PutSidebarView
void PutSidebarView(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view)
{
  LspClient *lsp_client;
  const char *sfont = window.res.pack.GetFont("font.sidebar") ? "font.sidebar" : "font.ui";
  switch (view) {
  case SidebarViewKind::HOME: {
    ExactColor home_heading{window.app->hl.GetOr(window.app->hl.Map("editor.scope.keyword"), {0x88CCFFFF}).color};
    ui.SetPadding(10, 10);
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetID("home_sidebar_scroll");
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      ui.SetInteractive(false);

      ui.MediaText(sfont, "Quick Actions", home_heading);
      ui.InsertGap(0, 8);
      if (Button(ui, "New File", false, sfont)) {
        OpenEmptyFile(window);
      }
      ui.InsertGap(0, 4);
      if (Button(ui, "Open File...", false, sfont)) {
        window.OpenFileDialog();
      }
      ui.InsertGap(0, 4);
      if (Button(ui, "Open Folder...", false, sfont)) {
        OpenFolderDialog(window);
      }
      ui.InsertGap(0, 4);
      if (Button(ui, "Save Session", false, sfont)) {
        auto captured = CaptureSession(window);
        window.app->session_storage.SaveSession(captured);
      }

      ui.InsertGap(0, 16);
      ui.MediaText(sfont, "Recent Files", home_heading);
      ui.InsertGap(0, 8);

      if (window.file_tree.has_value() && window.file_tree->GetRoot()) {
        int count = 0;
        auto *child = window.file_tree->GetChild(*window.file_tree->GetRoot());
        while (child && count < 15) {
          if (!child->is_directory) {
            std::string path_str = child->path.string();
            std::string file_name = FS::GetFileName(path_str);
            ui.BeginRow();
              ui.SetID(TempStringBuf::Fmt("home_file_%d", count));
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              ui.SetPadding(6, 3);
              ui.SetPointerCursor();
              if (ui.IsHovered()) ui.SetColor(0x444444FF);
              if (ui.IsClicked()) {
                TryOpenFile(window, path_str);
              }
              ui.MediaImage("img.icons.open_file", 14, 0xAAAAAAFF);
              ui.InsertGap(6, 0);
              ui.MediaText(sfont, file_name, 0xCCCCCCFF);
            ui.End();
            count++;
          }
          child = window.file_tree->GetSibling(*child);
        }
        if (count == 0) {
          ui.MediaText(sfont, "No files found.", 0xAAAAAAFF);
        }
      } else {
        ui.MediaText(sfont, "No project open.", 0xAAAAAAFF);
      }
    ui.End();
    break;
  }
  case SidebarViewKind::FILE_TREE:
    ui.SetPadding(10, 10);
    if (window.file_tree.has_value()) {
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetID("FileTree");
        ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
        ui.SetInteractive(false); // scroll container must not steal hover from child rows
        window.file_tree_drag.shown_target = std::move(window.file_tree_drag.drop_target);
        window.file_tree_drag.drop_target.clear();
        window.file_tree_drag.over_row = false;
        // Empty space in the tree is the root's menu (Create File, Paste);
        // registered before the rows, which sit on top of it.
        window.RegisterContextZone({.zone = RedactorWindow::ContextZone::FILE_TREE, .hash = ui.current->hash,
                                    .target_path = window.file_tree->GetRoot()->path.string()});
        PutFileTree(window, ui, *window.file_tree, *window.file_tree->GetRoot());
        // Empty space below the rows is the project root: how things get
        // moved out of folders without hunting for the root row.
        if (window.file_tree_drag.is_dragging && !window.file_tree_drag.over_row) {
          FocusElement *fe = window.focus.Get(ui.current->hash);
          SDL_FPoint mp = {(F32)window.focus.mouse_x, (F32)window.focus.mouse_y};
          std::string root = window.file_tree->GetRoot()->path.string();
          if (fe && SDL_PointInRectFloat(&mp, &fe->rect) && FileTree::CanMove(window.file_tree_drag.drag_path, root)) {
            window.file_tree_drag.drop_target = root;
          }
        }
      ui.End();
    } else {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.MediaText(sfont, "No project is open", 0xFFFFFFFF);
        ui.Spring(1);
        if (Button(ui, "Open something", false, sfont)) {
          OpenFolderDialog(window);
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

      lsp_client = window.GetEditor() ? window.GetEditor()->GetLSP() : nullptr;
      // print lsp diagnostics
      if (!lsp_client || lsp_client->diagnostics.empty()) {
        ui.MediaText(sfont, "No diagnostics available", 0xFFFFFFFF);
      } else {
        for (const auto & diag : lsp_client->diagnostics) {
          char diagnostic[1024];
          snprintf(diagnostic, sizeof(diagnostic), "(%zu-%zu): %s",
          diag.line_start + 1, diag.line_end + 1, diag.msg.c_str());
          ui.MediaText(sfont, diagnostic, 0xFFFFFFFF);
        }
      }

      ui.MediaText(sfont, "Profiling", 0x999999FF);
      Doctor::IterProfileStats([&](const Doctor::ProfileStat &stat) {
        char line[256];
        snprintf(line, sizeof(line), "%s: last %.2fms avg %.2fms max %.2fms (n=%zu)",
                 stat.name.c_str(), stat.last_us/1000.0, stat.avg_us/1000.0,
                 stat.max_us/1000.0, stat.count);
        ui.MediaText(sfont, line, 0xFFFFFFFF);
      });
    ui.End();
    break;
  case SidebarViewKind::EXTENSIONS:
    if (window.app->ext_host.extensions.size() == 0) {
      ui.SetPadding(10, 10);
      ui.MediaText(sfont, "No extensions found", 0xFFFFFFFF);
    }

    for (Ext &ext : window.app->ext_host.extensions) {
      ui.BeginRow();
        ui.SetID("ext_" + ext.name);
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(10, 10);
        ui.SetInteractive(true);
        if (ui.IsHovered()) {
          ui.SetColor(0x333333FF);
        }
        if (ui.IsClicked()) {
          auto &editors = window.app->editor_controller.editors;
          window.app->editor_controller.OpenSpecialEditor(*window.app->lsp_service, window.app->hl, SpecialEditorKind::EXTENSION_DETAIL, ext.name);
          for (int i = 0; i < (int)editors.size(); i++) {
            if (editors[i]->is_extension_detail && editors[i]->extension_name == ext.name) {
              EnsureEditorInTabs(window, i);
              break;
            }
          }
        }
        
        ui.BeginColumn();
          ui.SetPadding(20, 10);
          ui.MediaImage("img.icons.extensions", 32, ext.is_enabled ? 0xFFFFFFFF : 0x777777FF);
        ui.End();
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.MediaText(sfont, ext.name, ext.is_enabled ? 0xFFFFFFFF : 0x777777FF);
          ui.Spring(1.0f);
          ui.MediaText(sfont, ext.path, 0x999999FF);
        ui.End();
        ui.SetBorder(0, 0x444444FF, 0, 0);
      ui.End();
    }
    break;
  case SidebarViewKind::GIT:
    {
      if (!window.file_tree.has_value() || window.file_tree->GetRoot() == nullptr) {
        ui.SetPadding(10, 10);
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.MediaText(sfont, "No folder open.", 0xAAAAAAFF);
        ui.End();
        break;
      }
      std::string search_dir = GetProjectRoot(window);
      auto repo_opt = GitService::DetectRepo(search_dir);
      if (!repo_opt.has_value()) {
        ui.SetPadding(10, 10);
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimAuto());
          ui.MediaText(sfont, "Not a git repository", 0xAAAAAAFF);
        ui.End();
      } else {
        std::string repo_root = *repo_opt;
        window.RefreshGitInfo(repo_root);

        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          ui.SetID("git_sidebar_scroll");
          ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
          ui.SetInteractive(false);
          ui.SetPadding(10, 10);

          // Branch header and Stage All button
          ui.BeginRow();
            ui.SetID("git_branch_header");
            ui.SetInteractive(true);
            ui.SetPointerCursor();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(4, 4);
            if (ui.IsHovered()) ui.SetColor(0x333333FF);
            if (ui.IsClicked()) {
              window.git.branches_expanded = !window.git.branches_expanded;
            }
            std::string branch_chev = window.git.branches_expanded ? "\xe2\x96\xbe " : "\xe2\x96\xb8 ";
            std::string branch_text = branch_chev + "Branch: " + window.git.info.current_branch;
            if (window.git.info.ahead_behind.has_upstream) {
              if (window.git.info.ahead_behind.ahead > 0 || window.git.info.ahead_behind.behind > 0) {
                branch_text += " (";
                if (window.git.info.ahead_behind.ahead > 0) branch_text += "\xe2\x86\x91" + std::to_string(window.git.info.ahead_behind.ahead) + " ";
                if (window.git.info.ahead_behind.behind > 0) branch_text += "\xe2\x86\x93" + std::to_string(window.git.info.ahead_behind.behind);
                if (branch_text.back() == ' ') branch_text.pop_back();
                branch_text += ")";
              }
            } else {
              branch_text += " (no upstream)";
            }
            ui.MediaText(sfont, branch_text, 0x88CCFFFF);
            ui.Spring(1);
            if (Button(ui, "Stage All", false, sfont)) {
              GitService::StageAll(repo_root);
              window.RefreshGitInfo(repo_root, true);
            }
          ui.End();

          // Sync toolbar row (Fetch, Pull, Push)
          ui.BeginRow();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(4, 2);
            if (window.git.is_syncing) {
              ui.MediaText(sfont, window.git.sync_status.empty() ? "Syncing..." : window.git.sync_status, 0xE0AF68FF);
            } else {
              if (Button(ui, "git_fetch_btn", "Fetch", false, sfont)) {
                window.AsyncGitFetch();
              }
              ui.InsertGap(6, 0);
              if (Button(ui, "git_pull_btn", "Pull", false, sfont)) {
                window.AsyncGitPull();
              }
              ui.InsertGap(6, 0);
              std::string push_label = "Push";
              if (window.git.info.ahead_behind.has_upstream && window.git.info.ahead_behind.ahead > 0) {
                push_label = "Push (" + std::to_string(window.git.info.ahead_behind.ahead) + ")";
              }
              if (Button(ui, "git_push_btn", push_label, false, sfont)) {
                window.AsyncGitPush();
              }
              ui.Spring(1);
              if (Button(ui, "git_refresh_btn", "Refresh", false, sfont)) {
                window.RefreshGitInfo(repo_root, true);
              }
            }
          ui.End();

          if (window.git.branches_expanded) {
            ui.BeginColumn();
              ui.SetDims(ui.DimProp(1), ui.DimAuto());
              ui.SetPadding(4, 2);

              for (int b_idx = 0; b_idx < (int)window.git.info.branches.size(); b_idx++) {
                const std::string &branch_name = window.git.info.branches[b_idx];
                bool is_current = (branch_name == window.git.info.current_branch);
                bool is_history_target = (!window.git.history_ref.empty() ? (branch_name == window.git.history_ref) : is_current);
                bool log_clicked = false;
                bool switch_clicked = false;

                ui.BeginRow();
                  ui.SetID(TempStringBuf::Fmt("git_branch_%d", b_idx));
                  ui.SetDims(ui.DimProp(1), ui.DimAuto());
                  ui.SetPadding(6, 2);
                  if (!is_current) {
                    ui.SetInteractive(true);
                    ui.SetPointerCursor();
                    if (ui.IsHovered()) ui.SetColor(0x334466FF);
                    if (ui.IsClicked()) {
                      switch_clicked = true;
                    }
                  }
                  std::string prefix = is_current ? "* " : "  ";
                  uint32_t text_color = is_current ? 0x9ECE6AFF : (is_history_target ? 0xFFAA44FF : 0xCCCCCCFF);
                  ui.MediaText(sfont, prefix + branch_name, text_color);
                  ui.Spring(1);
                  if (Button(ui, is_history_target ? "Viewing" : "Log", false, sfont)) {
                    log_clicked = true;
                  }
                ui.End();

                if (log_clicked) {
                  if (is_history_target && !window.git.history_ref.empty()) {
                    window.git.history_ref.clear();
                  } else {
                    window.git.history_ref = branch_name;
                  }
                  window.git.commit_display_limit = 15;
                  window.RefreshGitInfo(repo_root, true);
                } else if (switch_clicked) {
                  if (GitService::SwitchBranch(repo_root, branch_name)) {
                    // Tabs with unsaved changes are flagged, not overwritten.
                    for (auto &ed : window.app->editor_controller.editors) ed->CheckDisk();
                    window.git.branches_expanded = false;
                    window.git.history_ref.clear();
                    window.RefreshGitInfo(repo_root, true, true);
                  } else {
                    window.error_view.Error("Git Switch Branch", "Failed to switch to \"" + branch_name + "\" — commit or stash local changes first.");
                  }
                }
              }

              ui.BeginRow();
                ui.SetDims(ui.DimProp(1), ui.DimAuto());
                ui.SetPadding(6, 4);
                if (window.git.new_branch_input.Render(ui, "New branch name...", true)) {}
                if (Button(ui, "Create", false, sfont)) {
                  if (!window.git.new_branch_input.buf.empty()) {
                    if (GitService::CreateBranch(repo_root, window.git.new_branch_input.buf)) {
                      window.git.new_branch_input.buf.clear();
                      window.git.new_branch_input.cursor = 0;
                      window.RefreshGitInfo(repo_root, true);
                    } else {
                      window.error_view.Error("Git Create Branch", "Failed to create branch \"" + window.git.new_branch_input.buf + "\"");
                    }
                  }
                }
              ui.End();
            ui.End();
          }

          // Commit box
          ui.BeginColumn();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(4, 4);
              if (window.git.commit_buf.Render(ui, "Commit message...", true)) {
                window.git.commit_input_active = true;
              }

            ui.BeginRow();
              ui.SetDims(ui.DimProp(1), ui.DimAuto());
              ui.SetPadding(0, 4);
              if (Button(ui, "Commit", false, sfont)) {
                if (!window.git.commit_buf.buf.empty()) {
                  GitService::Commit(repo_root, window.git.commit_buf.buf.c_str());
                  window.git.commit_buf.buf.clear(); window.git.commit_buf.cursor = 0;
                  window.git.commit_input_active = false;
                  window.RefreshGitInfo(repo_root, true, true);
                }
              }
            ui.End();
          ui.End();

          // Changed files list
          ui.BeginColumn();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(0, 6);
            ui.MediaText(sfont, "Changes:", 0xFFFFFFFF);
          ui.End();

          if (window.git.info.status_files.empty()) {
            ui.BeginRow();
              ui.SetPadding(4, 2);
              ui.MediaText(sfont, "Working tree clean", 0x88FF88FF);
            ui.End();
          } else {
            ui.BeginColumn();
              ui.SetDims(ui.DimProp(1), ui.DimAuto());
              for (auto &st : window.git.info.status_files) {
                bool is_conflicted = st.state == GitFileStatus::State::CONFLICTED;
                std::string row_id = "git_file_" + st.path + (st.is_staged ? "_staged" : "_unstaged");
                bool stage_btn_clicked = false;
                bool diff_btn_clicked = false;
                bool revert_btn_clicked = false;
                bool resolve_btn_clicked = false;

                ui.BeginRow();
                  ui.SetID(row_id);
                  ui.SetDims(ui.DimProp(1), ui.DimAuto());
                  ui.SetPadding(4, 2);
                  if (ui.IsHovered()) ui.SetColor(0x444444FF);
                  ui.SetPointerCursor();
                  bool row_clicked = ui.IsClicked();

                  const char *prefix = is_conflicted ? "[C]" : (st.is_staged ? "[S]" : "[U]");
                  Rgba color = is_conflicted ? 0xFFA500FF :
                    (st.is_staged ? 0x88FF88FF : (st.state == GitFileStatus::State::UNTRACKED ? 0xFF8888FF : 0xFFFF88FF));
                  ui.MediaText(sfont, prefix, color);
                  ui.BeginRow(); ui.SetDims(ui.DimPx(6), ui.DimAuto()); ui.End();
                  ui.MediaText(sfont, st.path, 0xFFFFFFFF);
                  ui.Spring(1);

                  if (Button(ui, st.is_staged ? "-" : "+", false, sfont)) {
                    stage_btn_clicked = true;
                  }
                  ui.BeginRow(); ui.SetDims(ui.DimPx(4), ui.DimAuto()); ui.End();
                  if (is_conflicted) {
                    if (Button(ui, "Resolve", false, sfont)) {
                      resolve_btn_clicked = true;
                    }
                  } else {
                    if (Button(ui, "Diff", false, sfont)) {
                      diff_btn_clicked = true;
                    }
                  }
                  ui.BeginRow(); ui.SetDims(ui.DimPx(4), ui.DimAuto()); ui.End();
                  if (Button(ui, "Revert", false, sfont)) {
                    revert_btn_clicked = true;
                  }
                ui.End();

                if (stage_btn_clicked) {
                  if (st.is_staged) {
                    GitService::UnstageFile(repo_root, st.path);
                  } else {
                    GitService::StageFile(repo_root, st.path);
                  }
                  window.RefreshGitInfo(repo_root, true);
                } else if (revert_btn_clicked) {
                  if (GitService::RevertFile(repo_root, st.path)) {
                    std::error_code ec;
                    std::filesystem::path reverted_abs = std::filesystem::absolute(std::filesystem::path(repo_root) / st.path, ec);
                    for (auto &ed : window.app->editor_controller.editors) {
                      if (ed && ed->file_target.is_file && !ed->is_diff) {
                        std::filesystem::path ed_abs = std::filesystem::absolute(ed->file_target.filename, ec);
                        if (!reverted_abs.empty() && ed_abs == reverted_abs) {
                          ed->ReloadFromFile();
                        }
                      }
                    }
                    window.RefreshGitInfo(repo_root, true, true);
                  } else {
                    window.error_view.Error("Git Revert", "Failed to revert " + st.path);
                  }
                } else if ((row_clicked && is_conflicted) || resolve_btn_clicked) {
                  // Conflicted files open as plain text (git already wrote the
                  // <<<<<<< / ======= / >>>>>>> markers into the working-tree
                  // copy), not a diff — each conflict block shows as a hunk
                  // with Accept Current / Incoming / Both, and the
                  // Next/Previous Change commands do the rest.
                  std::error_code ec;
                  std::filesystem::path abs = std::filesystem::absolute(std::filesystem::path(repo_root) / st.path, ec);
                  if (!ec) {
                    TryOpenFile(window, abs.string());
                    if (Editor *editor = window.GetEditor(); editor) {
                      editor->JumpToHunk(true);
                    }
                  }
                } else if (row_clicked || diff_btn_clicked) {
                  std::string file_diff = GitService::GetFileDiff(repo_root, st.path, st.is_staged);
                  if (!file_diff.empty()) {
                    try {
                      OpenDiffWithFallback(window, file_diff, st.path, true);
                    } catch (const std::exception &e) {
                      window.error_view.Error("Diff Error", e.what());
                    }
                  }
                }
              }
            ui.End();
          }

          // Stashes list
          ui.BeginRow();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(0, 6);
            std::string stash_header = std::string(window.git.stashes_expanded ? "▾ Stashes (" : "▸ Stashes (")
              + std::to_string(window.git.info.stashes.size()) + "):";
            if (Button(ui, "git_stashes_toggle_btn", stash_header, false, sfont)) {
              window.git.stashes_expanded = !window.git.stashes_expanded;
            }
            ui.Spring(1);
            if (Button(ui, "git_stash_btn", "Stash", false, sfont)) {
              window.GitStash(window.git.stash_msg_input.buf);
              window.git.stash_msg_input.buf.clear();
              window.git.stash_msg_input.cursor = 0;
            }
            if (!window.git.info.stashes.empty()) {
              ui.InsertGap(4, 0);
              if (Button(ui, "git_stash_pop_btn", "Pop", false, sfont)) {
                window.GitStashPop();
              }
            }
          ui.End();

          if (window.git.stashes_expanded) {
            ui.BeginColumn();
              ui.SetDims(ui.DimProp(1), ui.DimAuto());
              ui.SetPadding(4, 2);

              ui.BeginRow();
                ui.SetDims(ui.DimProp(1), ui.DimAuto());
                ui.SetPadding(2, 2);
                window.git.stash_msg_input.Render(ui, "Stash message (optional)...", true);
              ui.End();

              if (window.git.info.stashes.empty()) {
                ui.BeginRow();
                  ui.SetPadding(4, 2);
                  ui.MediaText(sfont, "No stashes found", 0x888888FF);
                ui.End();
              } else {
                for (size_t s_idx = 0; s_idx < window.git.info.stashes.size(); s_idx++) {
                  const auto &st = window.git.info.stashes[s_idx];
                  ui.BeginRow();
                    ui.SetID(TempStringBuf::Fmt("git_stash_row_%d", (int)s_idx));
                    ui.SetDims(ui.DimProp(1), ui.DimAuto());
                    ui.SetPadding(4, 2);
                    ui.BeginColumn();
                      ui.SetDims(ui.DimProp(1), ui.DimAuto());
                      std::string title = st.index_str + ": " + st.message;
                      ui.MediaText(sfont, title, 0xCCCCCCFF);
                      if (!st.date.empty()) {
                        ui.MediaText(sfont, st.date, 0x888888FF);
                      }
                    ui.End();
                    if (Button(ui, TempStringBuf::Fmt("git_stash_pop_%d", (int)s_idx), "Pop", false, sfont)) {
                      window.GitStashPop(st.index_str);
                    }
                    ui.InsertGap(4, 0);
                    if (Button(ui, TempStringBuf::Fmt("git_stash_drop_%d", (int)s_idx), "Drop", false, sfont)) {
                      window.GitStashDrop(st.index_str);
                    }
                  ui.End();
                }
              }
            ui.End();
          }

          // Recent commits list
          std::string active_history_ref = window.git.history_ref.empty() ? window.git.info.current_branch : window.git.history_ref;
          bool is_custom_history_ref = (!window.git.history_ref.empty() && window.git.history_ref != window.git.info.current_branch);

          ui.BeginRow();
            ui.SetDims(ui.DimProp(1), ui.DimAuto());
            ui.SetPadding(0, 8);
            std::string history_title = "History (" + (active_history_ref.empty() ? "HEAD" : active_history_ref) + "):";
            ui.MediaText(sfont, history_title, is_custom_history_ref ? 0xFFAA44FF : 0xFFFFFFFF);
            ui.Spring(1);
            if (is_custom_history_ref) {
              if (Button(ui, "Reset", false, sfont)) {
                window.git.history_ref.clear();
                window.git.commit_display_limit = 15;
                window.RefreshGitInfo(repo_root, true);
              }
              ui.InsertGap(4, 0);
            }
            if (Button(ui, window.git.show_ref_input ? "Close" : "Ref...", false, sfont)) {
              window.git.show_ref_input = !window.git.show_ref_input;
            }
          ui.End();

          if (window.git.show_ref_input) {
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1), ui.DimAuto());
              ui.SetPadding(2, 4);
              bool submitted = window.git.history_ref_input.Render(ui, "Branch, tag, or ref...", true);
              if (Button(ui, "Go", false, sfont) || submitted) {
                if (!window.git.history_ref_input.buf.empty()) {
                  window.git.history_ref = window.git.history_ref_input.buf;
                  window.git.commit_display_limit = 15;
                  window.git.show_ref_input = false;
                  window.RefreshGitInfo(repo_root, true);
                }
              }
            ui.End();
          }

          if (window.git.info.recent_commits.empty()) {
            ui.BeginRow();
              ui.SetPadding(4, 2);
              ui.MediaText(sfont, "No commits found for " + (active_history_ref.empty() ? "HEAD" : active_history_ref), 0x888888FF);
            ui.End();
          }

          for (auto &c : window.git.info.recent_commits) {
            std::string commit_id = "git_commit_" + c.hash;
            bool view_clicked = false;

            ui.BeginColumn();
              ui.SetID(commit_id);
              ui.SetDims(ui.DimProp(1), ui.DimAuto());
              ui.SetPadding(4, 2);
              ui.SetBorder(0, 0x444444FF, 0, 0);
              if (ui.IsHovered()) ui.SetColor(0x3A3A3AFF);
              ui.SetPointerCursor();
              bool row_clicked = ui.IsClicked();

              ui.BeginRow();
                ui.MediaText(sfont, c.short_hash, 0xFFAA44FF);
                ui.BeginRow(); ui.SetDims(ui.DimPx(6), ui.DimAuto()); ui.End();
                if (Button(ui, "View", false, sfont)) {
                  view_clicked = true;
                }
                ui.Spring(1);
                ui.MediaText(sfont, c.date, 0x888888FF);
              ui.End();
              ui.MediaText(sfont, c.summary, 0xCCCCCCFF);
            ui.End();

            if (row_clicked || view_clicked) {
              std::string commit_diff = GitService::GetCommitDiff(repo_root, c.hash);
              if (!commit_diff.empty()) {
                try {
                  auto [buf, ds] = DiffVisualizeRaw(commit_diff);
                  OpenDiffEditor(window, std::move(buf), std::move(ds), "Commit " + c.short_hash, false);
                } catch (const std::exception &e) {
                  window.error_view.Error("Commit Error", e.what());
                }
              }
            }
          }

          // Only offer more if the last fetch actually came back full —
          // fewer commits than asked for means we've hit the repo's root.
          if ((int)window.git.info.recent_commits.size() >= window.git.commit_display_limit) {
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1), ui.DimAuto());
              ui.SetPadding(4, 4);
              if (Button(ui, "Load more", false, sfont)) {
                window.git.commit_display_limit += 15;
                window.RefreshGitInfo(repo_root, true);
              }
            ui.End();
          }

          // File history — commits that touched whichever file is open in
          // the active editor. Recomputed only when that file changes.
          {
            Editor *active_ed = window.GetEditor();
            std::string active_abs;
            if (active_ed && active_ed->file_target.is_file && !active_ed->is_diff) {
              std::error_code ec;
              active_abs = std::filesystem::absolute(active_ed->file_target.filename, ec).string();
            }

            if (!active_abs.empty()) {
              std::error_code ec;
              std::string rel_path = std::filesystem::relative(active_abs, repo_root, ec).string();

              if (active_abs != window.git.file_history_path) {
                window.git.file_history = GitService::GetFileHistory(repo_root, rel_path);
                window.git.file_history_path = active_abs;
              }

              ui.BeginColumn();
                ui.SetDims(ui.DimProp(1), ui.DimAuto());
                ui.SetPadding(0, 8);
                ui.MediaText(sfont, "History for " + FS::GetFileName(active_abs) + ":", 0xFFFFFFFF);
              ui.End();

              if (window.git.file_history.empty()) {
                ui.BeginRow();
                  ui.SetPadding(4, 2);
                  ui.MediaText(sfont, "No history found for this file", 0x888888FF);
                ui.End();
              } else {
                for (auto &c : window.git.file_history) {
                  std::string commit_id = "git_filehist_" + c.hash;
                  bool view_clicked = false;

                  ui.BeginColumn();
                    ui.SetID(commit_id);
                    ui.SetDims(ui.DimProp(1), ui.DimAuto());
                    ui.SetPadding(4, 2);
                    ui.SetBorder(0, 0x444444FF, 0, 0);
                    if (ui.IsHovered()) ui.SetColor(0x3A3A3AFF);
                    ui.SetPointerCursor();
                    bool row_clicked = ui.IsClicked();

                    ui.BeginRow();
                      ui.MediaText(sfont, c.short_hash, 0xFFAA44FF);
                      ui.BeginRow(); ui.SetDims(ui.DimPx(6), ui.DimAuto()); ui.End();
                      if (Button(ui, "View", false, sfont)) {
                        view_clicked = true;
                      }
                      ui.Spring(1);
                      ui.MediaText(sfont, c.date, 0x888888FF);
                    ui.End();
                    ui.MediaText(sfont, c.summary, 0xCCCCCCFF);
                  ui.End();

                  if (row_clicked || view_clicked) {
                    std::string file_diff = GitService::GetCommitFileDiff(repo_root, c.hash, rel_path);
                    if (!file_diff.empty()) {
                      try {
                        auto [buf, ds] = DiffVisualizeRaw(file_diff);
                        OpenDiffEditor(window, std::move(buf), std::move(ds), FS::GetFileName(active_abs) + " @ " + c.short_hash, false);
                      } catch (const std::exception &e) {
                        window.error_view.Error("File History Error", e.what());
                      }
                    }
                  }
                }
              }
            }
          }

        ui.End(); // git_sidebar_scroll
      }
    }
    break;
  case SidebarViewKind::SEARCH: {
    ui.SetPadding(10, 10);
    SearchView &sv = window.search_view;

    // Search Mode Switcher: Text vs AI Semantic
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.SetPadding(2, 2);
      if (PutTextBtn(ui, "Text", "btn_search_text")) {
        sv.kind = SearchKind::TEXT;
        Buffer *buf = window.GetEditor() ? &window.GetEditor()->buffer : nullptr;
        sv.Execute(buf);
      }
      ui.InsertGap(6, 0);
      if (PutTextBtn(ui, "AI Semantic", "btn_search_semantic")) {
        sv.kind = SearchKind::SEMANTIC;
        sv.ExecuteSemantic(window.app->llm_service.retriever);
      }
      ui.InsertGap(8, 0);
      if (sv.kind == SearchKind::SEMANTIC) {
        std::string stats = std::string(TempStringBuf::Fmt("%zu chunks", window.app->llm_service.retriever.GetChunkCount()).data);
        ui.MediaText(sfont, stats, 0x9ECE6AFF);
      }
    ui.End();

    ui.InsertGap(0, 6);

    // Search query input row
    {
      const char *hint = (sv.kind == SearchKind::SEMANTIC) ? "Describe what to find..." : "Type to search...";
      if (sv.query_input.Render(ui, hint, true)) {
        sv.path_input.focused = false;
      }
    }

    ui.InsertGap(0, 4);

    if (sv.kind == SearchKind::TEXT) {
    // Path input row — shows project root when set, placeholder when file-only search
    if (sv.path_input.Render(ui, "Current file (click for project)", true)) {
      sv.query_input.focused = false;
      // If path is empty and we have a project, fill it with the project root
      if (sv.path_input.buf.empty() && window.file_tree.has_value()) {
        sv.path_input.buf = window.file_tree->GetRoot()->path.string();
        sv.path_input.cursor = sv.path_input.buf.size();
      }
    }

    // Clear path button — lets user go back to current-file search
    if (!sv.path_input.buf.empty()) {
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
          sv.path_input.buf.clear();
          sv.path_input.cursor = 0;
          sv.results.clear();
          sv.selected_result = -1;
        }
        ui.MediaText(sfont, "Clear path (search current file)", 0x888888FF);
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
        ui.MediaText(sfont, count_text.data, 0x999999FF);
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
          if (!sv.path_input.buf.empty() && display_file.substr(0, sv.path_input.buf.size()) == sv.path_input.buf) {
            display_file.remove_prefix(sv.path_input.buf.size());
            if (!display_file.empty() && display_file[0] == '/') {
              display_file.remove_prefix(1);
            }
          }
          snprintf(result_text.data, sizeof(result_text.data), "%.*s:%d: %s",
                   (int)display_file.size(), display_file.data(), result.line, result.text.c_str());
        }

        TempStringBuf item_id;
        snprintf(item_id.data, sizeof(item_id.data), "sr_%d", i);
        if (i == sv.selected_result) {
            if (auto *elem = window.focus.Get(ui.current->hash)) {
                // approximate scroll to make it visible
                float target_y = i * 28.0f;
                float viewport = elem->rect.h > 0 ? elem->rect.h : 800;
                if (-elem->scroll.y > target_y) elem->scroll.y = -target_y;
                else if (-elem->scroll.y + viewport < target_y + 30) elem->scroll.y = -(target_y + 30 - viewport);
            }
        }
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
            sv.query_input.focused = false;
            sv.path_input.focused = false;
            if (!result.file.empty()) {
              TryOpenFile(window, result.file);
            }
            Editor *editor = window.GetEditor();
            if (editor) {
              int line0 = result.line - 1;  // convert to 0-based
              editor->cursor_a = {line0, result.column};
              editor->cursor_b = {line0, result.column + (int)sv.query_input.buf.size()};
              // Scroll so the match is visible and centered
              editor->CenterScrollToCursor();
              editor->Focus();
            }
          }
          ui.MediaText(sfont, result_text.data, 0xCCCCCCFF);
        ui.End();
      }
    ui.End();
    break;
  }
  case SidebarViewKind::SQLITE: {
    window.sqlite_view.Draw(window, ui, window.res.pack);
    break;
  }
  case SidebarViewKind::AGENT:
    DrawAgentPanel(window, ui);
    break;
  case SidebarViewKind::PULLS:
    window.pr_view.Draw(window, ui);
    break;
  case SidebarViewKind::PLUGIN_PANEL: {
    auto it = window.app->ext_host.panels.find(window.plugin_panel);
    if (it != window.app->ext_host.panels.end() && window.app->ext_host.IsPluginEnabled(it->second.plugin) && it->second.has_root) {
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetID(window.plugin_panel.c_str());
        ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
        DeclarativeUiRenderer::Render(ui, it->second.root, &it->second.ui_state);
      ui.End();
    }
    break;
  }
  case SidebarViewKind::DEBUGGER: {
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetID("Debugger");
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);

    // Debug target: path to a compiled binary, used for C/C++/Rust
    // debugging since lldb-dap can't execute the open source file directly.
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 2);
      ui.MediaText(sfont, "Target (compiled langs):", 0x999999FF);
    ui.End();
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(4, 4);
      if (window.dap_target_input.Render(ui, "Path to compiled binary (C/C++/Rust)...", true)) {
        window.dap_repl_input.focused = false;
      }
    ui.End();

    // Debug Controls Toolbar
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(4, 4);
      ui.SetColor(0x282828FF);

      if (window.app->dap.state == DapSessionState::PAUSED) {
        if (PutTextBtn(ui, "Continue", "btn_dap_continue")) {
          window.app->dap.Continue();
        }
      } else if (window.app->dap.state == DapSessionState::RUNNING) {
        if (PutTextBtn(ui, "Pause", "btn_dap_pause")) {
          window.app->dap.Pause();
        }
      } else {
        if (PutTextBtn(ui, "Start", "btn_dap_start")) {
          auto *ed = window.GetEditor();
          if (ed && ed->file_target.is_file) {
            window.app->dap.StartDebuggingForFile(ed->file_target.filename);
          }
        }
      }

      if (window.app->dap.state == DapSessionState::PAUSED) {
        if (PutTextBtn(ui, "Next", "btn_dap_next")) {
          window.app->dap.StepOver();
        }
        if (PutTextBtn(ui, "In", "btn_dap_in")) {
          window.app->dap.StepInto();
        }
        if (PutTextBtn(ui, "Out", "btn_dap_out")) {
          window.app->dap.StepOut();
        }
      }

      if (window.app->dap.state == DapSessionState::RUNNING || window.app->dap.state == DapSessionState::PAUSED) {
        if (PutTextBtn(ui, "Restart", "btn_dap_restart")) {
          window.app->dap.RestartDebugging();
        }
        if (PutTextBtn(ui, "Stop", "btn_dap_stop")) {
          window.app->dap.StopDebugging();
        }
      }
    ui.End();

    // Session State Status Banner
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 4);
      std::string st_str = "Status: ";
      U32 st_col = 0x888888FF;
      switch (window.app->dap.state) {
        case DapSessionState::IDLE: st_str += "Idle"; st_col = 0x888888FF; break;
        case DapSessionState::INITIALIZING: st_str += "Starting..."; st_col = 0xE0AF68FF; break;
        case DapSessionState::RUNNING: st_str += "Running"; st_col = 0x73DACAFF; break;
        case DapSessionState::PAUSED:
          st_str += "Paused (" + window.app->dap.stopped_reason + ") Line " + std::to_string(window.app->dap.stopped_line);
          st_col = 0xFF9E64FF;
          break;
        case DapSessionState::STOPPED: st_str += "Stopped"; st_col = 0xF7768EFF; break;
      }
      ui.MediaText(sfont, st_str, st_col);
    ui.End();

    // Call Stack Section
    if (!window.app->dap.stack_frames.empty()) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(6, 2);
        ui.MediaText(sfont, "CALL STACK", 0xAAAAAAFF);
      ui.End();
      int f_idx = 0;
      for (const auto &frame : window.app->dap.stack_frames) {
        ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("dap_frame_%d", f_idx++));
          ui.SetInteractive(true);
          ui.SetPointerCursor();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(8, 2);
          if (ui.IsHovered()) ui.SetColor(0x334466FF);
          if (ui.IsClicked()) {
            window.app->dap.SelectStackFrame(frame.id);
            if (!frame.file.empty()) {
              window.app->editor_controller.OpenPath(*window.app->lsp_service, window.app->hl, frame.file);
              if (auto *ed = window.GetEditor()) {
                ed->cursor_a = {std::max(0, frame.line - 1), std::max(0, frame.column - 1)};
                ed->cursor_b = ed->cursor_a;
                ed->CenterScrollToCursor();
              }
            }
          }
          std::string f_text = frame.name + " (" + FS::GetFileName(frame.file) + ":" + std::to_string(frame.line) + ")";
          U32 f_color = (frame.id == window.app->dap.active_frame_id) ? 0x7AA2F7FF : 0xCCCCCCFF;
          ui.MediaText(sfont, f_text, f_color);
        ui.End();
      }
    }

    // Variables Section
    if (!window.app->dap.variables.empty()) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(6, 2);
        ui.MediaText(sfont, "VARIABLES", 0xAAAAAAFF);
      ui.End();
      for (const auto &var : window.app->dap.variables) {
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(8, 2);
          std::string v_text = var.name + " = " + var.value;
          if (!var.type.empty()) v_text += " (" + var.type + ")";
          ui.MediaText(sfont, v_text, 0x9ECE6AFF);
        ui.End();
      }
    }

    // Breakpoints Section
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 2);
      ui.MediaText(sfont, "BREAKPOINTS", 0xAAAAAAFF);
    ui.End();
    int bp_idx = 0;
    for (const auto &[file, bps] : window.app->dap.breakpoints) {
      for (const auto &bp : bps) {
        ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("dap_bp_%d", bp_idx++));
          ui.SetInteractive(true);
          ui.SetPointerCursor();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(8, 2);
          if (ui.IsHovered()) ui.SetColor(0x334466FF);
          if (ui.IsClicked()) {
            window.app->editor_controller.OpenPath(*window.app->lsp_service, window.app->hl, file);
            if (auto *ed = window.GetEditor()) {
              ed->cursor_a = {std::max(0, bp.line - 1), 0};
              ed->cursor_b = ed->cursor_a;
              ed->CenterScrollToCursor();
            }
          }
          std::string bp_text = "● " + FS::GetFileName(file) + ":" + std::to_string(bp.line);
          ui.MediaText(sfont, bp_text, 0xF7768EFF);
        ui.End();
      }
    }

    // Debug Console / REPL Section
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(6, 4);
      ui.MediaText(sfont, "DEBUG CONSOLE / REPL", 0xAAAAAAFF);
      ui.InsertGap(10, 0);
      if (PutTextBtn(ui, "Clear", "btn_dap_clear_console")) {
        window.app->dap.console_output.clear();
      }
    ui.End();

    // Output Log Area
    int out_start = std::max(0, (int)window.app->dap.console_output.size() - 25);
    for (size_t i = out_start; i < window.app->dap.console_output.size(); i++) {
      const auto &line = window.app->dap.console_output[i];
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
      window.dap_repl_input.Render(ui, "Evaluate expression (e.g. x + 1)...", true);
      if (PutTextBtn(ui, "Eval", "btn_dap_eval_btn")) {
        if (!window.dap_repl_input.buf.empty()) {
          std::string expr = window.dap_repl_input.buf;
          window.dap_repl_input.buf.clear();
          window.dap_repl_input.cursor = 0;
          window.app->dap.console_output.push_back("> " + expr);
          if (window.app->dap.state == DapSessionState::PAUSED) {
            window.app->dap.EvaluateExpression(expr, [&window](const std::string &res) {
              window.app->dap.console_output.push_back("= " + res);
            });
          } else {
            window.app->dap.console_output.push_back("[DAP] Cannot evaluate: debugger is not paused.");
          }
        }
      }
    ui.End();
    ui.End();
    break;
  }
  case SidebarViewKind::SETTINGS: {
    // Settings can be open in a tab at the same time.
    UiIdScope scope(ui, "sidebar");
    window.settings_view.Draw(window, ui);
    break;
  }
  case SidebarViewKind::OUTLINE: {
    PutOutlineView(window, ui);
    break;
  }
  }
}

// Stub implementations for RedactorWindow overloads
// These are temporary stubs during the Redactor -> RedactorWindow transition
// TODO: Implement these properly by adapting from Redactor versions


void PutOutlineView(RedactorWindow &window, UiBuilder &ui)
{
  F32 zoom = window.GetSidebarZoom(SidebarViewKind::OUTLINE);
  const char *sfont = window.res.pack.GetFont("font.sidebar") ? "font.sidebar" : "font.ui";
  const char *sfont_small = window.res.pack.GetFont("font.sidebar.small") ? "font.sidebar.small" : "font.ui.small";

  ui.SetPadding(8, 8);
  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.SetID("outline_sidebar_scroll");
    ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
    ui.SetInteractive(false);

    window.outline.filter.Render(ui, "Filter symbols...", true);
    ui.InsertGap(0, 6.0f * zoom);

    auto *ed = window.GetEditor();
    std::string cur_path = (ed && ed->file_target.is_file) ? ed->file_target.filename : "";

    if (cur_path.empty()) {
      ui.MediaText(sfont, "No active file", 0x888888FF);
      ui.End();
      return;
    }

    if (!window.outline.has_server) {
      ui.MediaText(sfont, "No language server for this file", 0x888888FF);
      ui.End();
      return;
    }

    if (window.outline.loading && window.outline.symbols.empty()) {
      ui.MediaText(sfont, "Loading symbols...", 0x888888FF);
      ui.End();
      return;
    }

    if (window.outline.symbols.empty()) {
      ui.MediaText(sfont, "No symbols found in file", 0x888888FF);
      ui.End();
      return;
    }

    std::string filter_str = window.outline.filter.buf;
    for (char &c : filter_str) c = (char)std::tolower((unsigned char)c);

    auto fuzzy_match = [](std::string_view needle, std::string_view text) -> bool {
      if (needle.empty()) return true;
      size_t i = 0;
      for (char c : text) {
        if (std::tolower((unsigned char)c) == (unsigned char)needle[i]) {
          i++;
          if (i == needle.size()) return true;
        }
      }
      return false;
    };

    auto get_symbol_color = [](int kind) -> Rgba {
      switch (kind) {
        case 5:  // Class
        case 11: // Interface
        case 23: // Struct
        case 26: // TypeParameter
          return 0xE5C07BFF; // Yellow / Gold
        case 6:  // Method
        case 9:  // Constructor
        case 12: // Function
          return 0x61AFEFFF; // Blue
        case 7:  // Property
        case 8:  // Field
        case 13: // Variable
        case 14: // Constant
          return 0x98C379FF; // Green
        case 10: // Enum
        case 22: // EnumMember
          return 0xC678DDFF; // Purple
        case 2:  // Module
        case 3:  // Namespace
        case 4:  // Package
          return 0x56B6C2FF; // Cyan
        default:
          return 0xCCCCCCFF;
      }
    };

    const auto &symbols = window.outline.symbols;
    size_t count = symbols.size();
    size_t rendered_count = 0;

    for (size_t i = 0; i < count; i++) {
      const auto &sym = symbols[i];

      bool has_children = (i + 1 < count && symbols[i + 1].depth > sym.depth);
      std::string key = sym.container + "::" + sym.name + ":" + std::to_string(sym.line);
      bool is_collapsed = window.outline.collapsed.count(key) > 0;

      if (!filter_str.empty()) {
        if (!fuzzy_match(filter_str, sym.name)) {
          continue;
        }
      }

      rendered_count++;

      ui.BeginRow();
        ui.SetID(TempStringBuf::Fmt("outl_row_%zu", i).data);
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(4.0f * zoom, 3.0f * zoom);
        ui.SetPointerCursor();
        if (ui.IsHovered()) {
          ui.SetColor(0x444444FF);
        }

        F32 indent = (filter_str.empty() ? (sym.depth * 14.0f) : 0.0f) * zoom;
        if (indent > 0) {
          ui.InsertGap(indent, 0);
        }

        bool toggle_clicked = false;
        if (has_children && filter_str.empty()) {
          const char *chevron = is_collapsed ? "img.icons.expand" : "img.icons.collapse";
          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("outl_ch_%zu", i).data);
            ui.SetPointerCursor();
            ui.SetPadding(2, 2);
            ui.MediaImage(chevron, 10.0f * zoom, 0xAAAAAAFF);
            if (ui.IsClicked()) {
              toggle_clicked = true;
              if (is_collapsed) window.outline.collapsed.erase(key);
              else window.outline.collapsed.insert(key);
            }
          ui.End();
          ui.InsertGap(4.0f * zoom, 0);
        } else if (filter_str.empty()) {
          ui.InsertGap(14.0f * zoom, 0);
        }

        ui.MediaImage("img.icons.autocomplete", 12.0f * zoom, get_symbol_color(sym.kind));
        ui.InsertGap(6.0f * zoom, 0);

        ui.MediaText(sfont, sym.name, 0xFFFFFFFF);

        if (!sym.detail.empty()) {
          ui.InsertGap(6.0f * zoom, 0);
          ui.MediaText(sfont_small, sym.detail, 0x888888FF);
        }

        ui.Spring(1.0f);

        ui.MediaText(sfont_small, ":" + std::to_string(sym.line + 1), 0x777777FF);

        if (ui.IsClicked() && !toggle_clicked) {
          window.outline.pending_jump = sym;
        }
      ui.End();

      if (is_collapsed && filter_str.empty()) {
        while (i + 1 < count && symbols[i + 1].depth > sym.depth) {
          i++;
        }
      }
    }

    if (rendered_count == 0 && !filter_str.empty()) {
      ui.MediaText(sfont, "No matching symbols", 0x888888FF);
    }

  ui.End();
}

