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

void MaximizeOrRestore(SDL_Window *window);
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

void PutTitleBar(RedactorWindow &window, UiBuilder &ui)
{
      ui.BeginRow();
        ui.SetID("titlebar");
        // HACK!!
        window.titlebar_hash = ui.current->hash;
        ui.SetBorder(0, 0x444444FF, 0, 0);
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

        if (PutIconButton(ui, "img.icons.open_empty", 21, "new_empty", false, "New File")) {
          OpenEmptyFile(window);
        }
        if (PutIconButton(ui, "img.icons.open_file", 21, "open_file", false, "Open File")) {
          window.OpenFileDialog();
        }
        if (PutIconButton(ui, "img.icons.open_dir", 21, "open_dir", false, "Open Folder")) {
          OpenFolderDialog(window);
        }

        window.tab_drag.drop_zones.clear();

        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          
          // Tab drag threshold check — use SDL state since focus.mouse_down
          // is cleared every frame by FocusManager::Clear()
          if (window.tab_drag.pending) {
            bool mouse_held = (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0;
            if (mouse_held) {
              F32 dx = (F32)window.focus.mouse_x - window.tab_drag.start_x;
              F32 dy = (F32)window.focus.mouse_y - window.tab_drag.start_y;
              if (dx*dx + dy*dy > 25.0f) {
                window.tab_drag.dragging = true;
                window.tab_drag.pending = false;
                SDL_CaptureMouse(true);
              }
            } else {
              window.tab_drag = {};
            }
          }
        ui.End();

#ifndef REDACTOR_WEB
        // Window controls: the page is the window in a browser, so there is
        // nothing to minimize, maximize or close.
        ui.BeginRow();
          ui.SetPadding(10, 10);
        ui.End();
        if (PutIconButton(ui, "img.icons.minimize", 21, "minimize", false, "Minimize")) {
          SDL_MinimizeWindow(window.sdl_window);
        }
        if (PutIconButton(ui, "img.icons.maximize", 21, "maximize", false, "Maximize")) {
          MaximizeOrRestore(window.sdl_window);
        }
        if (PutIconButton(ui, "img.icons.close", 21, "close", false, "Close")) {
          RequestCloseWindow(window);
        }
#endif
      ui.End();
}

void PutTabDragOverlay(RedactorWindow &window, UiBuilder &ui)
{
  if (!window.tab_drag.dragging) return;

  auto [out_w, out_h] = window.GetOutputSize();

  F32 phys_mx = (F32)window.focus.mouse_x;
  F32 phys_my = (F32)window.focus.mouse_y;
  bool mouse_in_window = phys_mx >= 0 && phys_mx < out_w && phys_my >= 0 && phys_my < out_h;

  window.tab_drag.drop_leaf_id = 0;
  window.tab_drag.drop_split_dir = DockSplitDirection::NONE;

  // Drop indicator line or dock split preview — only when mouse is within this window
  if (mouse_in_window) {
    // drop_zones accumulates entries from every pane's tab bar this frame
    // (each PutPaneTabBar call appends to the same vector), tagged with
    // which leaf they belong to. Scope to the pane actually under the
    // cursor before using them for anything — otherwise, e.g., reordering
    // tabs within a lower/right split pane computed its insertion
    // indicator from zone[0], which is whichever pane happened to be
    // rendered first (usually the top-left one), making the indicator
    // appear in the wrong pane's tab bar entirely.
    DockNode *hovered_leaf = window.dock.FindLeafAt(phys_mx, phys_my);
    std::vector<RedactorWindow::TabDropZone> zones_here;
    if (hovered_leaf) {
      for (auto &z : window.tab_drag.drop_zones) {
        if (z.leaf_id == hovered_leaf->id) zones_here.push_back(z);
      }
    }

    bool over_tabs = false;
    F32 tab_bar_y = 0;
    if (!zones_here.empty()) {
      FocusElement *first_tab = window.focus.Get(zones_here[0].hash);
      if (first_tab && phys_my >= first_tab->rect.y && phys_my <= first_tab->rect.y + first_tab->rect.h) {
        over_tabs = true;
        tab_bar_y = first_tab->rect.y;
      }
    }

    if (over_tabs) {
      int insert_pos = (int)zones_here.size();
      for (int z = 0; z < (int)zones_here.size(); z++) {
        if (phys_mx < zones_here[z].center_x) {
          insert_pos = z;
          break;
        }
      }

      F32 indicator_x = 0;
      if (insert_pos < (int)zones_here.size()) {
        FocusElement *target = window.focus.Get(zones_here[insert_pos].hash);
        indicator_x = target ? target->rect.x : zones_here[insert_pos].center_x;
      } else {
        FocusElement *last = window.focus.Get(zones_here.back().hash);
        indicator_x = last ? (last->rect.x + last->rect.w) : zones_here.back().center_x;
      }

      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        // The Y padding used to be a hardcoded "2" (top of the whole
        // window) regardless of which pane's tab bar this indicator was
        // for — harmless for the single top-left pane, but for any other
        // pane the indicator rendered at the top of the window instead
        // of over that pane's own tab row. Use the hovered pane's actual
        // tab bar position instead.
        ui.SetPadding(indicator_x / window.scale - 1, tab_bar_y / window.scale + 2);
        ui.BeginColumn();
          ui.SetDims(ui.DimPx(2), ui.DimPx(30));
          ui.SetColor(0x4488FFFF);
        ui.End();
      ui.End();
    } else {
      // Split drop zones
      DockNode *leaf = hovered_leaf;
      if (leaf) {
        Rect r = leaf->computed_rect;
        float edge_w = r.w * 0.2f;
        float edge_h = r.h * 0.2f;

        // Only the right and bottom edges create a split (the new pane
        // always appears to the right of / below the one you dragged
        // onto) — dragging near the left or top edge intentionally does
        // nothing here, rather than creating a split that pushes the
        // existing pane's content to the right/bottom.
        bool is_right = phys_mx > r.x + r.w - edge_w;
        bool is_bottom = phys_my > r.y + r.h - edge_h;

        if (is_right || is_bottom) {
          window.tab_drag.drop_leaf_id = leaf->id;
          Rect preview = r;
          if (is_right) {
             window.tab_drag.drop_split_dir = DockSplitDirection::HORIZONTAL;
             window.tab_drag.drop_split_first = false;
             preview.x += preview.w / 2;
             preview.w /= 2;
          } else if (is_bottom) {
             window.tab_drag.drop_split_dir = DockSplitDirection::VERTICAL;
             window.tab_drag.drop_split_first = false;
             preview.y += preview.h / 2;
             preview.h /= 2;
          }
          
          ui.BeginScreen();
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
            ui.SetPadding(preview.x / window.scale, preview.y / window.scale);
            ui.BeginColumn();
              ui.SetDims(ui.DimPx(preview.w / window.scale), ui.DimPx(preview.h / window.scale));
              ui.SetColor(0x4488FF66);
            ui.End();
          ui.End();
        }
      }
    }
  }

  // Floating tooltip near cursor
  if (mouse_in_window) {
    F32 tip_x = phys_mx / window.scale + 12;
    F32 tip_y = phys_my / window.scale + 12;
    F32 log_win_w = (F32)out_w / window.scale;
    F32 log_win_h = (F32)out_h / window.scale;
    if (tip_x > log_win_w - 100) tip_x = log_win_w - 100;
    if (tip_y > log_win_h - 30) tip_y = log_win_h - 30;

    ui.BeginScreen();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      ui.SetPadding(tip_x, tip_y);
      ui.BeginRow();
        ui.SetColor(0x333333EE);
        ui.SetBorder(0x666666FF);
        ui.SetPadding(6, 4);
        ui.MediaText("font.ui", window.tab_drag.title, 0xCCCCCCFF);
      ui.End();
    ui.End();
  }
}

void PutEditorArea(RedactorWindow &window, UiBuilder &ui)
{
          ui.BeginScreen();
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
              PutDockNode(window, ui, window.dock.root.get());
            ui.End();
            if (!window.app->embed && window.GetEditor() && !window.GetEditor()->IsSpecialTab()) {
              ui.BeginRow();
                ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
                ui.SetPadding(10, 10);
                ui.SetAlign(1.0f, 1.0f);
                ui.BeginRow();
                  // Its rect is the window's, for clicks: they're the buttons', not the text's.
                  // (Not "editor_": the window reads that prefix as a leaf id.)
                  ui.SetID("tool_buttons");
                  window.editor_tools_hash = ui.current->hash;
                  ui.SetColor(0x333333FF);
                  ui.SetBorder(0x444444FF);
                  if (window.GetEditor()->is_table) {
                    if (Button(ui, "Table View")) {
                      window.GetEditor()->ToggleTableView(window.res.pack);
                      window.app->editor_controller.LoadTableSettings(*window.GetEditor());
                    }
                  }
                  if (window.GetEditor()->is_markdown) {
                    Editor &md = *window.GetEditor();
                    if (Button(ui, md.show_preview ? "Source" : "Preview", false, "font.ui.h1")) md.SetShowPreview(!md.show_preview);
                  }
                  if (PutIconButton(ui, "img.icons.expand", 21, "expand", false, "Zoom In", true)) {
                    window.font_scale += 0.1;
                  }
                  if (PutIconButton(ui, "img.icons.collapse", 21, "collapse", false, "Zoom Out", true)) {
                    window.font_scale -= 0.1;
                  }
                  window.font_scale = Math::Clamp(window.font_scale, 0.25f, 4.0f);
                ui.End();
              ui.End();
            }
          ui.End();
}

void PutTerminalArea(RedactorWindow &window, UiBuilder &ui)
{
  if (window.layout.show_term) {
    // Terminal mode (--terminal): the panel is the whole window, and its tab
    // bar is the title bar (dragging, window buttons).
    bool standalone = window.app->terminal_only;
    ui.BeginColumn();
      ui.SetID("terminal_wrapper");
      if (!standalone) ui.SetBorder(0x444444FF, 0, 0, 0);
      ui.SetDims(ui.DimProp(1.0f), standalone ? ui.DimProp(1.0f) : ui.DimPx(window.layout.terminal_height));

      // Terminal Tab Bar
      ui.BeginRow();
        if (standalone) {
          ui.SetID("terminal_titlebar");
          window.titlebar_hash = ui.current->hash;
        }
        ui.SetDims(ui.DimProp(1.0f), ui.DimPx(26));
        ui.SetColor(0x1E1E1EFF);
        ui.SetBorder(0, 0, 0x333333FF, 0);

        // Drag-to-reorder: while a tab is held, crossing a neighbouring tab's
        // midpoint swaps the two, so the tab follows the cursor (and a click
        // never moves anything). The button state comes from SDL, as for
        // editor tabs, because focus.mouse_down is cleared every frame.
        int &dragged = window.term_tab_drag;
        bool mouse_held = (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0;
        if (!mouse_held || dragged >= (int)window.terminals.size()) dragged = -1;
        std::vector<F32> tab_centers(window.terminals.size(), -1.0f);  // -1: not laid out yet

        int tab_to_close = -1;
        for (size_t i = 0; i < window.terminals.size(); i++) {
          auto &term = window.terminals[i];
          bool is_active = (i == window.active_terminal_idx);
          bool is_split_other = (window.split_terminal && window.terminals.size() >= 2 &&
                                 ((window.active_terminal_idx == window.split_left_idx && i == window.split_right_idx) ||
                                  (window.active_terminal_idx == window.split_right_idx && i == window.split_left_idx)));
          std::string title = !term->m_vt.title.empty() ? term->m_vt.title : term->title;

          ui.BeginRow();
            ui.SetID((UZ)(0x7E80 + i));
            if (FocusElement *fe = window.focus.Get(ui.current->hash)) {
              tab_centers[i] = fe->rect.x + fe->rect.w * 0.5f;
            }
            ui.SetPointerCursor();
            ui.SetPadding(8, 4);
            ui.SetAlign(0, 0.5f);
            if (is_active) {
              ui.SetColor(0x2D2D2DFF);
              ui.SetBorder(0, 0, 0x007ACCFF, 0);
            } else if (is_split_other) {
              ui.SetColor(0x252528FF);
              ui.SetBorder(0, 0, 0x666666FF, 0);
            } else if (ui.IsHovered()) {
              ui.SetColor(0x252526FF);
            }

            ui.MediaImage("img.icons.term", 12, is_active ? 0xFFFFFFFF : 0x888888FF);
            ui.BeginRow(); ui.SetDims(ui.DimPx(4), ui.DimAuto()); ui.End();
            ui.MediaText("font.ui", title, is_active ? 0xFFFFFFFF : 0xAAAAAAFF);

            if (window.terminals.size() > 1) {
              ui.BeginRow(); ui.SetDims(ui.DimPx(6), ui.DimAuto()); ui.End();
              ui.BeginRow();
                ui.SetID((UZ)(0x8E80 + i));
                ui.SetPointerCursor();
                ui.SetPadding(2, 2);
                ui.MediaImage("img.icons.close", 10, ui.IsHovered() ? 0xFFFFFFFF : 0x777777FF);
                if (ui.IsClicked()) {
                  tab_to_close = (int)i;
                }
              ui.End();
            }

            if (ui.IsClicked()) {
              window.FocusTerminalIndex(i);
              dragged = (int)i;
            }
          ui.End();
        }

        if (tab_to_close != -1) {
          dragged = -1;
          window.CloseTerminal(tab_to_close);
        } else if (dragged >= 0) {
          F32 mx = (F32)window.focus.mouse_x;
          size_t from = (size_t)dragged;
          if (from + 1 < tab_centers.size() && tab_centers[from + 1] >= 0 && mx > tab_centers[from + 1]) {
            window.MoveTerminal(from, from + 1);
            dragged++;
          } else if (from > 0 && tab_centers[from - 1] >= 0 && mx < tab_centers[from - 1]) {
            window.MoveTerminal(from, from - 1);
            dragged--;
          }
        }

        // '+' button to add new terminal tab
        ui.BeginRow();
          ui.SetID("new_term_tab");
          ui.SetPointerCursor();
          ui.SetPadding(6, 4);
          ui.SetAlign(0.5f, 0.5f);
          if (ui.IsHovered()) ui.SetColor(0x333333FF);
          ui.MediaText("font.ui", "+", 0xAAAAAAFF);
          if (ui.IsClicked()) {
            window.CreateTerminal();
          }
        ui.End();

        // Spacer
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.End();

        ui.BeginRow();
          ui.SetID("term_split_btn");
          ui.SetPointerCursor();
          ui.SetPadding(6, 4);
          ui.SetAlign(0.5f, 0.5f);
          if (window.split_terminal) ui.SetColor(0x007ACC66);
          else if (ui.IsHovered()) ui.SetColor(0x333333FF);
          ui.MediaText("font.ui", "||", window.split_terminal ? 0xFFFFFFFF : 0xAAAAAAFF);
          if (ui.IsClicked()) {
            window.ToggleSplitTerminal();
          }
        ui.End();

        if (PutIconButton(ui, "img.icons.expand", 18, "term_zoom_in", false, "Zoom In")) {
          window.terminal_font_scale = Math::Clamp(window.terminal_font_scale + 0.1f, 0.25f, 4.0f);
        }
        if (PutIconButton(ui, "img.icons.collapse", 18, "term_zoom_out", false, "Zoom Out")) {
          window.terminal_font_scale = Math::Clamp(window.terminal_font_scale - 0.1f, 0.25f, 4.0f);
        }

        auto BarButton = [&](ConstCStr id, ConstCStr icon) -> bool {
          bool clicked = false;
          ui.BeginRow();
            ui.SetID(id);
            ui.SetPointerCursor();
            ui.SetPadding(6, 4);
            ui.SetAlign(0.5f, 0.5f);
            if (ui.IsHovered()) ui.SetColor(0x333333FF);
            ui.MediaImage(icon, 12, 0x888888FF);
            clicked = ui.IsClicked();
          ui.End();
          return clicked;
        };

        if (standalone) {
          if (BarButton("term_minimize", "img.icons.minimize")) SDL_MinimizeWindow(window.sdl_window);
          if (BarButton("term_maximize", "img.icons.maximize")) MaximizeOrRestore(window.sdl_window);
          if (BarButton("term_close_window", "img.icons.close")) RequestCloseWindow(window);
        } else if (BarButton("close_term_dock", "img.icons.close")) {
          window.layout.show_term = false;
          if (window.GetEditor()) window.GetEditor()->is_focused = true;
        }
      ui.End();

      // Terminal Body
      ui.BeginRow();
        ui.SetPadding(6, 6);
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        if (!window.split_terminal || window.terminals.size() < 2) {
          ui.BeginRow();
            ui.SetID("term");
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          ui.End();
        } else {
          // Left pane
          ui.BeginRow();
            ui.SetID("term");
            ui.SetDims(ui.DimProp(0.5f), ui.DimProp(1.0f));
          ui.End();
          // Split divider
          ui.BeginRow();
            ui.SetDims(ui.DimPx(2), ui.DimProp(1.0f));
            ui.SetColor(0x333333FF);
          ui.End();
          // Right pane
          ui.BeginRow();
            ui.SetID("term_split");
            ui.SetDims(ui.DimProp(0.5f), ui.DimProp(1.0f));
          ui.End();
        }
      ui.End();
    ui.End();
  }
}

void PutAccessoryBar(RedactorWindow &window, UiBuilder &ui)
{
  if (!window.show_accessory_bar) return;

  ui.BeginRow();
    ui.SetID("accessory_bar");
    ui.SetDims(ui.DimProp(1.0f), ui.DimPx(34));
    ui.SetColor(0x1E1E24FF);
    ui.SetBorder(0x3A3A42FF);
    ui.SetPadding(4, 2);
    ui.SetAlign(0.0f, 0.5f);

    auto KeyBtn = [&](const char *id, const char *label, bool active, auto on_click) {
      ui.BeginRow();
        ui.SetID(id);
        ui.SetDims(ui.DimAuto(), ui.DimProp(1.0f));
        ui.SetPadding(8, 2);
        ui.SetPointerCursor();
        ui.SetAlign(0.5f, 0.5f);
        if (active) {
          ui.SetColor(0x3B82F6FF);
        } else if (ui.IsHovered()) {
          ui.SetColor(0x32323DFF);
        } else {
          ui.SetColor(0x282830FF);
        }
        ui.SetBorder(0x40404FFF);
        ui.MediaText("font.ui.small", label, active ? 0xFFFFFFFF : 0xDDDDDDFF);
        if (ui.IsClicked()) {
          on_click();
        }
      ui.End();
      ui.InsertGap(3, 0);
    };

    // ESC
    KeyBtn("acc_esc", "ESC", false, [&]() {
      window.HandleAccessoryKey(SDLK_ESCAPE);
    });

    // TAB
    KeyBtn("acc_tab", "TAB", false, [&]() {
      window.HandleAccessoryKey(SDLK_TAB);
    });

    // CTRL (latching)
    KeyBtn("acc_ctrl", "CTRL", window.accessory_ctrl_latched, [&]() {
      window.accessory_ctrl_latched = !window.accessory_ctrl_latched;
    });

    // ALT (latching)
    KeyBtn("acc_alt", "ALT", window.accessory_alt_latched, [&]() {
      window.accessory_alt_latched = !window.accessory_alt_latched;
    });

    // Brackets and punctuation
    const char *symbols[] = { "{", "}", "[", "]", "(", ")", "/", "\\", "|", "~", ":", ";", "\"", "'", "=" };
    for (const char *sym : symbols) {
      std::string btn_id = std::string("acc_sym_") + sym;
      KeyBtn(btn_id.c_str(), sym, false, [&, sym]() {
        window.HandleAccessoryKey(SDLK_UNKNOWN, sym);
      });
    }

    // Directional arrows
    KeyBtn("acc_left", "<", false, [&]() {
      window.HandleAccessoryKey(SDLK_LEFT);
    });
    KeyBtn("acc_down", "v", false, [&]() {
      window.HandleAccessoryKey(SDLK_DOWN);
    });
    KeyBtn("acc_up", "^", false, [&]() {
      window.HandleAccessoryKey(SDLK_UP);
    });
    KeyBtn("acc_right", ">", false, [&]() {
      window.HandleAccessoryKey(SDLK_RIGHT);
    });

    // Keyboard toggle button
    KeyBtn("acc_kbd", "KBD", false, [&]() {
      if (SDL_TextInputActive(window.sdl_window)) {
        SDL_StopTextInput(window.sdl_window);
      } else {
        SDL_StartTextInput(window.sdl_window);
      }
    });

  ui.End();
}

void PutStatusBar(RedactorWindow &window, UiBuilder &ui)
{
          if (window.GetEditor() && !window.GetEditor()->IsSpecialTab()) {
            auto *editor = window.GetEditor();
            StatusBar status_bar(ui);

            // Remote Connection Badge
            if (window.app && window.app->remote_client) {
              auto r_state = window.app->remote_client->GetState();
              switch (r_state) {
              case RemoteConnectionState::Connected:
                status_bar.Add("🌐 Remote: Connected");
                break;
              case RemoteConnectionState::Connecting:
                status_bar.Add("🔄 Remote: Connecting…");
                break;
              case RemoteConnectionState::Reconnecting:
                status_bar.Add("⚠️ Remote: Reconnecting…");
                break;
              case RemoteConnectionState::Failed:
                status_bar.Add("❌ Remote: Failed");
                break;
              case RemoteConnectionState::Disconnected:
                status_bar.Add("⭕ Remote: Disconnected");
                break;
              }
            }

            // Vim Mode Badge
            if (editor->vim_mode) {
              if (editor->vim_state.mode == VimMode::COMMAND) {
                status_bar.Add(TempStringBuf::Fmt("%c%s", editor->vim_state.command_prefix, editor->vim_state.command_buffer.c_str()));
              } else {
                status_bar.Add(TempStringBuf::Fmt("-- %s --", editor->vim_state.GetModeString()));
              }
            }

            // The start of a shortcut sequence, waiting for the rest: "Ctrl+K ..."
            if (!window.keymap.pending.empty()) {
              status_bar.Add(FormatKeySequence(window.keymap.pending) + " \xe2\x80\xa6");
            }

            // Current git branch
            if (window.git.info.is_repo && !window.git.info.current_branch.empty()) {
              status_bar.Add(window.git.info.current_branch);
            }

            std::string pr_status = window.pr_view.StatusText();
            if (!pr_status.empty()) status_bar.Add(pr_status);

            // Zoom indicator when non-default zoom is active (click to reset)
            if (std::abs(window.font_scale - 1.0f) > 0.01f) {
              if (status_bar.AddButton("status_zoom_editor", TempStringBuf::Fmt("Zoom: %d%%", (int)std::lround(window.font_scale * 100.0f)).c_str())) {
                window.ZoomResetTarget("editor");
              }
            }
            if (window.layout.show_term && std::abs(window.terminal_font_scale - 1.0f) > 0.01f) {
              if (status_bar.AddButton("status_zoom_term", TempStringBuf::Fmt("Term: %d%%", (int)std::lround(window.terminal_font_scale * 100.0f)).c_str())) {
                window.ZoomResetTarget("terminal");
              }
            }
            // Sidebar zoom lives here, not in each view's header: - / level (click to reset) / +
            if (window.layout.show_sidebar_panel) {
              F32 sb_zoom = window.GetSidebarZoom(window.sidebar_view);
              if (status_bar.AddButton("status_zoom_sidebar_out", "-")) window.ZoomOutTarget("sidebar");
              if (status_bar.AddButton("status_zoom_sidebar", TempStringBuf::Fmt("Sidebar: %d%%", (int)std::lround(sb_zoom * 100.0f)).c_str())) {
                window.ZoomResetTarget("sidebar");
              }
              if (status_bar.AddButton("status_zoom_sidebar_in", "+")) window.ZoomInTarget("sidebar");
            }

            if (editor->is_image) {
              const auto &iv = editor->image_view;
              if (iv.loaded) {
                status_bar.Add(TempStringBuf::Fmt("%dx%d px", (int)iv.image_w, (int)iv.image_h).data);
                std::string zoom_str = TempStringBuf::Fmt("Zoom: %.0f%%%s", iv.zoom * 100.0f, iv.fit_mode ? " (Fit)" : "").data;
                if (status_bar.AddButton("status_image_zoom", zoom_str)) {
                  if (editor->image_view.fit_mode) {
                    editor->image_view.SetZoom100();
                  } else {
                    editor->image_view.SetFitMode(true);
                  }
                }
                if (iv.file_size > 0) {
                  std::string sz;
                  if (iv.file_size < 1024) sz = std::to_string(iv.file_size) + " B";
                  else if (iv.file_size < 1024 * 1024) sz = TempStringBuf::Fmt("%.1f KB", iv.file_size / 1024.0f).data;
                  else sz = TempStringBuf::Fmt("%.2f MB", iv.file_size / (1024.0f * 1024.0f)).data;
                  status_bar.Add(sz);
                }
                status_bar.Add("Image");
              } else if (!iv.error_msg.empty()) {
                status_bar.Add("Image: " + iv.error_msg);
              }
            } else {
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

              // Diagnostics Summary
              if (auto *lsp = editor->GetLSP(); lsp && !lsp->diagnostics.empty()) {
                int error_count = 0;
                int warning_count = 0;
                for (const auto &diag : lsp->diagnostics) {
                  if (diag.severity == 1) error_count++;
                  else if (diag.severity == 2) warning_count++;
                }
                if (error_count > 0 || warning_count > 0) {
                  std::string diag_str;
                  if (error_count > 0) diag_str += TempStringBuf::Fmt("✕ %d ", error_count).c_str();
                  if (warning_count > 0) diag_str += TempStringBuf::Fmt("⚠ %d", warning_count).c_str();
                  status_bar.Add(diag_str);
                }
              }

              // The file's language server, whether it's working yet, and what
              // it reports doing (indexing...).
              if (auto *lsp = editor->GetLSP()) {
                std::string state = lsp->json_rpc.HasExited() ? " (stopped)"
                                    : lsp->state != LspState::INIT_DONE ? " (starting)"
                                    : !lsp->progress.empty() ? " (" + LspProgressText(lsp->progress.front()) + ")"
                                    : "";
                status_bar.Add(lsp->name + state);
              }

              status_bar.Add(TempStringBuf::Fmt("Ln %u/%u, Col %u%s",
                (unsigned)(editor->cursor_a.line + 1),
                (unsigned)editor->buffer.lines.size(),
                (unsigned)(editor->cursor_a.column + 1),
                sel_buf));

              // Current-line blame. Only meaningful when the buffer matches
              // what's on disk — line numbers in a dirty buffer don't line up
              // with `git blame`'s view of the file, so skip it while dirty
              // (and force a re-blame once it's saved again).
              if (editor->file_target.is_file && !editor->is_diff) {
                if (editor->is_dirty) {
                  window.git.blame_was_dirty = true;
                } else {
                  std::error_code ec;
                  std::string abs_path = std::filesystem::absolute(editor->file_target.filename, ec).string();
                  if (abs_path != window.git.blame_path || window.git.blame_was_dirty) {
                    window.git.blame.clear();
                    if (auto repo = GitService::DetectRepo(std::filesystem::path(abs_path).parent_path().string())) {
                      std::string rel = std::filesystem::relative(abs_path, *repo, ec).string();
                      window.git.blame = GitService::GetBlame(*repo, rel);
                    }
                    window.git.blame_path = abs_path;
                    window.git.blame_was_dirty = false;
                  }

                  int line = editor->cursor_a.line;
                  if (line >= 0 && line < (int)window.git.blame.size()) {
                    const auto &bl = window.git.blame[line];
                    if (bl.uncommitted) {
                      status_bar.Add("Uncommitted change");
                    } else if (!bl.hash.empty()) {
                      std::string summary = bl.summary;
                      if (summary.size() > 50) summary = summary.substr(0, 47) + "...";
                      status_bar.Add(bl.short_hash + " " + bl.author + ": " + summary);
                    }
                  }
                }
              }
            }
          }
}

void PutCompletions(RedactorWindow &window, UiBuilder &ui)
{
    window.hover_popup_rect = {}; // set again below if the hover popup is drawn
    if (auto *ed = window.GetEditor()) {
      auto completions = ed->GetCompletions();
      if (completions.size() > 0) {
        Rect cursor_rect = ed->GetCursorRect(window.res.pack);
        int selected = ed->completion_selected;
        ui.BeginScreen();
          ui.SetDims(ui.DimProp(1), ui.DimProp(1));
          ui.SetPadding(cursor_rect.x / window.scale, (cursor_rect.y + cursor_rect.h) / window.scale);
          ui.BeginColumn();
            ui.SetOverflow(UiOverflow::CLIP, UiOverflow::CLIP);
            ui.SetBorder(0x444444FF);
            ui.SetColor(0x222222FF);
            int i = 0;
            for (auto &completion : completions) {
              ui.BeginRow();
                ui.SetID(TempStringBuf::Fmt("completion_%d", i));
                ui.SetInteractive(true);
                ui.SetPointerCursor();
                ui.SetPadding(4, 2);
                if (i == selected || ui.IsHovered()) {
                  ui.SetColor(0x444488FF);
                }
                if (ui.IsClicked()) {
                  ed->AcceptCompletion(i);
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

      // Hover popup, as markdown: a debugger value, the diagnostics on the
      // cursor's line, and the server's documentation.
      std::string hover_md;

      // 1. DAP Debugger variable inspection
      if (window.app->dap.state == DapSessionState::PAUSED) {
        std::string var_name = ed->GetWordAtCursor();
        if (!var_name.empty()) {
          for (const auto &var : window.app->dap.variables) {
            if (var.name == var_name) {
              hover_md = "**Debug** " + MdEscape(var.name + (!var.type.empty() ? (": " + var.type) : "") + " = " + var.value);
              break;
            }
          }
        }
      }

      // 2. LSP Diagnostics
      if (ed->GetLSP()) {
        for (const auto &diag : ed->GetLSP()->diagnostics) {
          if ((UZ)ed->cursor_a.line >= diag.line_start && (UZ)ed->cursor_a.line <= diag.line_end) {
            const char *prefix = diag.severity == 1 ? "**Error** " : diag.severity == 2 ? "**Warning** " : "**Info** ";
            if (!hover_md.empty()) hover_md += "\n\n";
            hover_md += prefix + MdEscape(diag.msg);
          }
        }
      }

      // 3. LSP Hover Documentation
      if (ed->show_hover && ed->lsp_hover) {
        if (!hover_md.empty()) hover_md += "\n\n---\n\n";
        hover_md += ed->lsp_hover->text;
      }
      if (!hover_md.empty() && (ed->show_hover || (window.app->dap.state == DapSessionState::PAUSED && ed->is_hovered))) {
        constexpr F32 PAD_X = 10, PAD_Y = 8, MAX_W = 640;
        constexpr U64 KEY = 1;
        Rect cursor_rect = ed->GetCursorRect(window.res.pack);
        auto [out_w, out_h] = window.GetOutputSize();
        F32 screen_w = (F32)out_w / window.scale, screen_h = (F32)out_h / window.scale;
        MarkdownView &md = window.hover_markdown;

        // As wide as its text, up to MAX_W; up to half the window tall, and
        // longer docs scroll.
        F32 width = md.ContentWidth(window, ui, KEY, hover_md, Math::Max(100.0f, Math::Min(MAX_W, screen_w - 20 - 2 * PAD_X)));
        F32 content_h = md.ContentHeight(ui, KEY);
        F32 max_h = Math::Max(120.0f, screen_h * 0.5f);
        bool scrolls = content_h > max_h;
        F32 box_h = Math::Min(content_h, max_h) + 2 * PAD_Y;

        // Below the cursor, or above it when there isn't room below.
        F32 x = Math::Max(10.0f, Math::Min(cursor_rect.x / window.scale, screen_w - width - 2 * PAD_X - 10));
        F32 y = (cursor_rect.y + cursor_rect.h + 4) / window.scale;
        F32 above = (cursor_rect.y - 4) / window.scale - box_h;
        if (y + box_h > screen_h - 10 && above >= 10) y = above;

        F32 box_w = width + 2 * PAD_X;
        window.hover_popup_rect = {x * window.scale, y * window.scale, box_w * window.scale,
                                   (scrolls ? box_h : content_h + 2 * PAD_Y) * window.scale};

        MarkdownView::Options options;
        options.on_link = [](const std::string &link) {
          if (link.rfind("http://", 0) == 0 || link.rfind("https://", 0) == 0) SDL_OpenURL(link.c_str());
        };
        ui.BeginScreen();
          ui.SetDims(ui.DimProp(1), ui.DimProp(1));
          ui.SetPadding(x, y);
          ui.BeginColumn();
            ui.SetID("hover_popup");
            ui.SetDims(ui.DimPx(box_w), scrolls ? ui.DimPx(box_h) : ui.DimAuto());
            if (scrolls) ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
            ui.SetBorder(0x556688FF);
            ui.SetColor(0x1E222AFF);
            ui.SetPadding(PAD_X, PAD_Y);
            md.Put(window, ui, KEY, hover_md, width, options);
          ui.End();
        ui.End();
      }

      // Signature Help Tooltip (textDocument/signatureHelp)
      if (ed->show_signature_help && ed->lsp_signature_help) {
        const auto &sig_help = *ed->lsp_signature_help;
        if (!sig_help.signatures.empty()) {
          int sig_idx = sig_help.active_signature;
          if (sig_idx < 0 || sig_idx >= (int)sig_help.signatures.size()) sig_idx = 0;
          const auto &active_sig = sig_help.signatures[sig_idx];

          int param_idx = active_sig.active_parameter >= 0 ? active_sig.active_parameter : sig_help.active_parameter;
          std::string active_param_doc;
          if (param_idx >= 0 && param_idx < (int)active_sig.parameters.size()) {
            active_param_doc = active_sig.parameters[param_idx].documentation;
          }

          Rect cursor_rect = ed->GetCursorRect(window.res.pack);
          auto [out_w, out_h] = window.GetOutputSize();
          float pad_x = cursor_rect.x / window.scale;
          float pad_y = (cursor_rect.y - 45.0f) / window.scale; // Render above cursor line
          if (pad_y < 10.0f) {
            pad_y = (cursor_rect.y + cursor_rect.h + 4) / window.scale; // fallback below
          }
          float max_x = ((float)out_w / window.scale) - 360.0f;
          if (pad_x > max_x && max_x > 10.0f) {
            pad_x = max_x;
          }
          if (pad_x < 10.0f) {
            pad_x = 10.0f;
          }

          ui.BeginScreen();
            ui.SetDims(ui.DimProp(1), ui.DimProp(1));
            ui.SetPadding(pad_x, pad_y);
            ui.BeginColumn();
              ui.SetBorder(0x007ACCFF);
              ui.SetColor(0x1E222AFA);
              ui.SetPadding(8, 6);

              // Signature label with overload count
              ui.BeginRow();
                if (sig_help.signatures.size() > 1) {
                  char count_buf[32];
                  snprintf(count_buf, sizeof(count_buf), "(%d/%zu) ", sig_idx + 1, sig_help.signatures.size());
                  ui.MediaText("font.code", count_buf, 0x888888FF);
                }
                ui.MediaText("font.code", active_sig.label, 0xFFFFFFFF);
              ui.End();

              // Active parameter / signature doc
              if (!active_param_doc.empty()) {
                ui.BeginRow();
                  ui.MediaText("font.code", active_param_doc, 0x5C9CD6FF);
                ui.End();
              } else if (!active_sig.documentation.empty()) {
                ui.BeginRow();
                  ui.MediaText("font.code", active_sig.documentation, 0xAAAAAAFF);
                ui.End();
              }
            ui.End();
          ui.End();
        }
      }
    }

}

static void PutTabContextMenu(RedactorWindow &window, ContextMenu &menu)
{
  DockNode *leaf = window.dock.FindNode(window.context_menu.leaf_id);
  int pos = window.context_menu.tab_pos;
  if (!leaf || pos < 0 || pos >= (int)leaf->tabs.size()) return;
  int count = (int)leaf->tabs.size();
  Editor *editor = window.app->editor_controller.GetEditorAt(leaf->tabs[pos]);

  // ReorderTab takes the insertion point before the tab is taken out.
  if (menu.AddButton("Move Left", pos > 0)) {
    ReorderTab(window, leaf->id, pos, leaf->id, pos - 1);
  }
  if (menu.AddButton("Move Right", pos + 1 < count)) {
    ReorderTab(window, leaf->id, pos, leaf->id, pos + 2);
  }
#ifndef REDACTOR_WEB
  // The window commands act on the active tab, so make it this one first.
  auto run_on_tab = [&](const char *command_id) {
    window.dock.active_leaf_id = leaf->id;
    window.dock.SelectTab(leaf->id, pos);
    CommandContext ctx(window);
    window.app->commands.Execute(command_id, ctx);
  };
  if (menu.AddButton("Move to New Window")) {
    run_on_tab("workbench.action.moveTabToNewWindow");
  }
  if (window.app->windows.size() > 1 && menu.AddButton("Move to Next Window")) {
    run_on_tab("workbench.action.moveTabToNextWindow");
  }
#endif
  if (editor && editor->file_target.is_file && !editor->review && menu.AddButton("Rename...")) {
    window.file_ops.rename_open = true;
    window.file_ops.rename_target = editor->file_target.filename;
    window.file_ops.rename_input.buf = FS::GetFileName(editor->file_target.filename);
    window.file_ops.rename_input.cursor = window.file_ops.rename_input.buf.size();
    window.file_ops.rename_input.focused = true;
  }
  // Only for files that exist on disk, not untitled or not-yet-saved buffers.
  std::error_code ec;
  if (editor && editor->file_target.is_file && !editor->is_diff && !editor->review &&
      std::filesystem::is_regular_file(editor->file_target.filename, ec)) {
    namespace fs = std::filesystem;
    fs::path abs = fs::absolute(editor->file_target.filename, ec).lexically_normal();
    fs::path root = fs::absolute(GetProjectRoot(window), ec).lexically_normal();
    fs::path rel = abs.lexically_relative(root);
    // Outside the project there is no meaningful relative path.
    bool in_project = !rel.empty() && *rel.begin() != "..";
    if (menu.AddButton("Copy Path")) {
      SDL_SetClipboardText(abs.string().c_str());
    }
    if (menu.AddButton("Copy Relative Path", in_project)) {
      SDL_SetClipboardText(rel.string().c_str());
    }
  }
  if (menu.AddButton("Close")) {
    CloseTab(window, leaf->id, (size_t)pos);
  }
}

static void PutTableContextMenu(RedactorWindow &window, ContextMenu &menu, Editor &editor)
{
  TableView &tv = *editor.table_view;
  TableView::Sel sel = tv.Selection();
  if (menu.AddButton("Copy")) SDL_SetClipboardText(tv.CopyText(editor).c_str());
  bool editable = !editor.read_only;
  if (editable) {
    if (menu.AddButton("Paste", Clipboard::HasText())) {
      std::string clip = Clipboard::GetText();
      if (!clip.empty()) {
        tv.Paste(editor, clip);
      }
    }
    if (menu.AddButton("Clear")) tv.ClearSelection(editor);
    if (menu.AddButton("Insert Row Above")) tv.InsertRows(editor, false);
    if (menu.AddButton("Insert Row Below")) tv.InsertRows(editor, true);
    if (menu.AddButton("Delete Rows")) tv.DeleteRows(editor);
    if (menu.AddButton("Insert Column Left")) tv.InsertColumns(editor, false);
    if (menu.AddButton("Insert Column Right")) tv.InsertColumns(editor, true);
    if (menu.AddButton("Delete Columns")) tv.DeleteColumns(editor);
  }
  bool columns = tv.sel_mode == TableView::SelMode::COLUMNS;
  if (menu.AddButton(columns ? "Hide Columns" : "Hide Column")) {
    if (columns) tv.HideColumns(sel.col0, sel.col1);
    else tv.HideColumns(tv.active_col, tv.active_col);
  }
  if (menu.AddButton("Show All Columns", !tv.hidden.empty())) tv.ShowAllColumns();
  if (menu.AddButton("Fit Column Width")) tv.FitColumn(editor, window.res.pack, tv.active_col);
  if (menu.AddButton(tv.header ? "Don't Use First Row as Header" : "Use First Row as Header")) tv.SetHeader(!tv.header);
}

static void PutEditorContextMenu(RedactorWindow &window, ContextMenu &menu)
{
  DockNode *leaf = window.dock.FindNode(window.context_menu.leaf_id);
  Editor *editor = leaf ? window.app->editor_controller.GetEditorAt(leaf->editor_index) : nullptr;
  if (!editor) return;
  if (editor->table_view) {
    PutTableContextMenu(window, menu, *editor);
    return;
  }

  bool editable = !editor->read_only;
  if (menu.AddButton("Cut", editable)) editor->Cut();
  if (menu.AddButton("Copy")) editor->Copy();
  if (menu.AddButton("Paste", editable && SDL_HasClipboardText())) editor->Paste();
  if (menu.AddButton("Select All")) editor->SelectAll();
  if (menu.AddButton("Select Line")) editor->SelectLine();

  if (editor->file_target.is_file && !editor->file_target.filename.empty()) {
    const std::string &file = editor->file_target.filename;
    int line = editor->cursor_a.line + 1;  // breakpoints are 1-based
    auto lines = window.app->dap.GetBreakpointLines(file);
    bool has_breakpoint = std::find(lines.begin(), lines.end(), line) != lines.end();
    if (menu.AddButton(has_breakpoint ? "Remove Breakpoint" : "Add Breakpoint")) {
      window.app->dap.ToggleBreakpoint(file, line);
    }
  }
}

void PutContextMenu(RedactorWindow &window, UiBuilder &ui)
{
    if (!window.context_menu.open) return;
    // Nothing that has a menu was right-clicked (minimap, title bar, ...).
    if (window.context_menu.zone == RedactorWindow::ContextZone::NONE) {
      window.context_menu.open = false;
      return;
    }

    ui.BeginScreen();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetPadding(window.context_menu.pos.x/window.scale, window.context_menu.pos.y/window.scale);
      {
        ContextMenu context_menu(ui);
        window.context_menu.hash = context_menu.hash;
        switch (window.context_menu.zone) {
        case RedactorWindow::ContextZone::FILE_TREE: {
          bool is_root = (window.context_menu.target_path == GetProjectRoot(window));

          if (!is_root) {
            if (context_menu.AddButton("Copy")) {
              window.file_ops.clipboard_path = window.context_menu.target_path;
            }
          }
          if (!window.file_ops.clipboard_path.empty()) {
            if (context_menu.AddButton("Paste")) {
              std::string target_dir = FileTree::TargetDir(window.context_menu.target_path);
              FileTree::OpResult copied = FileTree::Copy(window.file_ops.clipboard_path, target_dir);
              if (!copied.error.empty()) {
                window.error_view.Error("Paste failed", copied.error);
              }
              window.app->FilesChanged();
            }
          }
          if (!is_root) {
            if (context_menu.AddButton("Rename")) {
              window.file_ops.rename_open = true;
              window.file_ops.rename_target = window.context_menu.target_path;
              window.file_ops.rename_input.buf = FS::GetFileName(window.file_ops.rename_target); window.file_ops.rename_input.cursor = window.file_ops.rename_input.buf.size();
              window.file_ops.rename_input.focused = true;
            }
            if (context_menu.AddButton("Remove")) {
              window.file_ops.remove_open = true;
              window.file_ops.remove_target = window.context_menu.target_path;
              window.popup_nav.selected = 1;  // default to "No" so accidental Enter doesn't delete
            }
          }
          if (context_menu.AddButton("Create File")) {
            window.file_ops.create_open = true;
            window.file_ops.create_target_dir = FileTree::TargetDir(window.context_menu.target_path);
            window.file_ops.create_input.buf.clear(); window.file_ops.create_input.cursor = 0;
            window.file_ops.create_input.focused = true;
          }
          break;
        }
        case RedactorWindow::ContextZone::TAB:
          PutTabContextMenu(window, context_menu);
          break;
        case RedactorWindow::ContextZone::EDITOR:
          PutEditorContextMenu(window, context_menu);
          break;
        case RedactorWindow::ContextZone::NONE:
          break;
        }
      }
    ui.End();

    if (window.context_menu.closing) window.context_menu = {};
}

void PutPopups(RedactorWindow &window, UiBuilder &ui)
{
    // Consumed by whichever popup is open this frame; harmless no-op if none is.
    bool confirm = window.popup_nav.confirm_pressed;
    bool cancel = window.popup_nav.cancel_pressed;
    window.popup_nav.confirm_pressed = false;
    window.popup_nav.cancel_pressed = false;

    window.pr_view.dialog.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel);

    if (window.github_consent.open) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Allow GitHub access?",
        .msg = "The plugin \"" + window.github_consent.plugin + "\" wants to read this project's open pull\n"
               "requests and issues from GitHub, using the gh tool. It can't run other commands\n"
               "or merge anything. The permission lasts until Redactor is closed.",
        .options = {"Allow", "Deny"},
      }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel)) {
      case 0:
        window.github_consent.open = false;
        window.popup_nav.selected = 1;
        window.app->ext_host.github.Answer(window.github_consent.plugin, true);
        break;
      case 1:
        window.github_consent.open = false;
        window.popup_nav.selected = 1;
        window.app->ext_host.github.Answer(window.github_consent.plugin, false);
        break;
      }
    }

    if (window.git_consent.open) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Allow Git access?",
        .msg = "The plugin \"" + window.git_consent.plugin + "\" wants to access this project's Git\n"
               "repository to view status, stage, commit, or manage branches and stashes.\n"
               "The permission lasts until Redactor is closed.",
        .options = {"Allow", "Deny"},
      }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel)) {
      case 0:
        window.git_consent.open = false;
        window.popup_nav.selected = 1;
        window.app->ext_host.git.Answer(window.git_consent.plugin, true);
        break;
      case 1:
        window.git_consent.open = false;
        window.popup_nav.selected = 1;
        window.app->ext_host.git.Answer(window.git_consent.plugin, false);
        break;
      }
    }

    if (window.unsaved.changes) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Unsaved changes",
        .msg = "Are you sure you want to close without saving?",
        .options = {"Yes", "No"},
      }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel)) {
      case 0: {
        if (window.unsaved.file_index >= 0 && window.unsaved.file_index < (IZ)window.app->editor_controller.editors.size()) {
          auto &ed = window.app->editor_controller.editors[window.unsaved.file_index];
          window.app->crash_recovery.ClearBuffer(ed->file_target.filename);
        }
        if (window.unsaved.closing_window) {
          // Discard this document from every leaf in the window — we're
          // tearing the whole window down, not closing one tab.
          ForceCloseTab(window, window.unsaved.file_index);
        } else {
          ForceCloseTabInstance(window, window.unsaved.pending_leaf_id, window.unsaved.pending_tab_position);
        }
        window.unsaved.file_index = 0;
        window.unsaved.pending_leaf_id = 0;
        window.unsaved.pending_tab_position = 0;
        window.unsaved.changes = false;
        window.popup_nav.selected = 1;
        // If closing the whole window, continue to the next dirty tab
        if (window.unsaved.closing_window) {
          int next_dirty = FindFirstDirtyTab(window);
          if (next_dirty >= 0) {
            window.unsaved.changes = true;
            window.unsaved.file_index = next_dirty;
          } else {
            window.unsaved.closing_window = false;
            window.pending_close = true;
          }
        }
        break;
      }
      case 1:
        window.unsaved.file_index = 0;
        window.unsaved.changes = false;
        window.unsaved.closing_window = false;  // cancel window close
        window.popup_nav.selected = 1;
        break;
      }
    }

    if (window.save_conflict) {
      Editor *ed = nullptr;
      for (auto &open : window.app->editor_controller.editors) {
        if (open.get() == window.save_conflict) ed = open.get();
      }
      if (!ed) {
        window.save_conflict = nullptr; // closed meanwhile
      } else {
        I64 chosen = Popup{
          .icon = PopupIcon::WARNING,
          .title = "Changed on disk",
          .msg = FS::GetFileName(ed->file_target.filename) + " was changed on disk since you opened or saved it.\n"
                 "Overwrite it with your version, or reload it and lose your changes?",
          .options = {"Overwrite", "Reload", "Cancel"},
        }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel);
        if (chosen >= 0) {
          window.save_conflict = nullptr;
          window.popup_nav.selected = 1;
        }
        if (chosen == 0) {
          if (window.GetEditor() == ed) {
            SaveEditorNow(window);
          } else {
            ed->SaveFormatted();
          }
        } else if (chosen == 1) {
          ed->ReloadFromFile();
        }
      }
    }

    if (window.error_view.errors.size()) {
      ErrorPopup &first = window.error_view.errors[0];
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = first.title,
        .msg = first.msg,
        .options = {"OK"},
      }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel)) {
      case 0:
        window.error_view.errors.erase(window.error_view.errors.begin());
        window.popup_nav.selected = 0;
        break;
      }
    }

    if (window.file_ops.remove_open) {
      switch (Popup{
        .icon = PopupIcon::WARNING,
        .title = "Delete File",
        .msg = "Are you sure you want to delete " + FS::GetFileName(window.file_ops.remove_target) + "?",
        .options = {"Yes", "No"},
      }.Display(ui, window.res.pack, window.popup_nav.selected, confirm, cancel)) {
      case 0:
        {
          FileTree::OpResult removed = FileTree::Remove(window.file_ops.remove_target);
          if (!removed.error.empty()) {
            window.error_view.Error("Delete failed", removed.error);
          }
          window.app->FilesChanged();
          window.file_ops.remove_open = false;
          window.popup_nav.selected = 1;
        }
        break;
      case 1:
        window.file_ops.remove_open = false;
        window.popup_nav.selected = 1;
        break;
      }
    }

    if (window.file_ops.rename_open) {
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
            window.file_ops.rename_input.Render(ui, "New name...", true);
          ui.End();
        ui.End();
      ui.End();
    }

    if (window.file_ops.create_open) {
      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetAlign(0.5f, 0.5f);
        ui.BeginColumn();
          ui.SetBorder(0x555555FF);
          ui.SetColor(0x222222EE);
          ui.SetPadding(20, 20);
          ui.BeginRow();
            ui.MediaText("font.ui", "Create File in " + FS::GetFileName(window.file_ops.create_target_dir) + ":", 0xFFFFFFFF);
          ui.End();
          ui.BeginRow();
            ui.SetColor(0x111111FF);
            ui.SetBorder(0x555555FF);
            ui.SetPadding(5, 5);
            ui.SetDims(ui.DimPx(300), ui.DimAuto());
            window.file_ops.create_input.Render(ui, "File or folder name...", true);
          ui.End();
        ui.End();
      ui.End();
    }

    if (window.search.show) {
      auto [out_w, out_h] = window.GetOutputSize();

      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetPadding((out_w / window.scale) - 480, 10);
        ui.BeginColumn();
          ui.SetBorder(0x555555FF);
          ui.SetColor(0x222222EE);
          ui.SetPadding(8, 6);

          // Find Row
          ui.BeginRow();
            // Toggle Replace mode
            ui.BeginRow();
              ui.SetID("toggle_replace_mode");
              ui.SetColor(window.search.replace_mode ? 0x556688FF : 0x333333FF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", window.search.replace_mode ? "v" : ">", 0xFFFFFFFF);
              if (ui.IsClicked()) {
                window.search.replace_mode = !window.search.replace_mode;
              }
            ui.End();
            ui.InsertGap(6, 6);

            ui.MediaText("font.ui", "Find:", 0xAAAAAAFF);
            ui.InsertGap(6, 6);
            window.search.buf.Render(ui, "Search...", false);
            ui.InsertGap(8, 8);

            // Match count
            if (!window.search.matches.empty()) {
              ui.MediaText("font.ui", TempStringBuf::Fmt("[%d/%d]", (int)window.search.match_index + 1, (int)window.search.matches.size()), 0x88FF88FF);
            } else if (!window.search.buf.buf.empty()) {
              ui.MediaText("font.ui", "[No matches]", 0xFF8888FF);
            }
            ui.InsertGap(8, 8);

            // Prev Match button
            ui.BeginRow();
              ui.SetID("search_prev");
              ui.SetColor(0x3A3A3AFF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", "<", 0xCCCCCCFF);
              if (ui.IsClicked()) {
                window.SearchPrevMatch();
              }
            ui.End();
            ui.InsertGap(4, 4);

            // Next Match button
            ui.BeginRow();
              ui.SetID("search_next");
              ui.SetColor(0x3A3A3AFF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", ">", 0xCCCCCCFF);
              if (ui.IsClicked()) {
                window.SearchNextMatch();
              }
            ui.End();
            ui.InsertGap(6, 6);

            // Case sensitivity toggle button
            ui.BeginRow();
              ui.SetID("search_match_case");
              ui.SetColor(window.search.match_case ? 0x4466AAFF : 0x333333FF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", "Aa", window.search.match_case ? 0xFFFFFFFF : 0x888888FF);
              if (ui.IsClicked()) {
                window.search.match_case = !window.search.match_case;
                window.UpdateSearchMatches();
              }
            ui.End();
            ui.InsertGap(6, 6);

            // Close button
            ui.BeginRow();
              ui.SetID("search_close");
              ui.SetColor(0x3A3A3AFF);
              ui.SetBorder(0x444444FF);
              ui.SetPointerCursor();
              ui.SetPadding(6, 2);
              ui.MediaText("font.ui", "X", 0xCCCCCCFF);
              if (ui.IsClicked()) {
                window.search.show = false;
                window.search.buf.focused = false;
                window.search.replace_buf.focused = false;
              }
            ui.End();
          ui.End();

          // Replace Row (when replace_mode is active)
          if (window.search.replace_mode) {
            ui.InsertGap(4, 4);
            ui.BeginRow();
              ui.InsertGap(20, 20);
              ui.MediaText("font.ui", "Replace:", 0xAAAAAAFF);
              ui.InsertGap(6, 6);
              window.search.replace_buf.Render(ui, "Replace with...", false);
              ui.InsertGap(8, 8);

              // Replace button
              ui.BeginRow();
                ui.SetID("search_btn_replace");
                ui.SetColor(0x3A3A3AFF);
                ui.SetBorder(0x444444FF);
                ui.SetPointerCursor();
                ui.SetPadding(8, 2);
                ui.MediaText("font.ui", "Replace", 0xCCCCCCFF);
                if (ui.IsClicked()) {
                  window.ReplaceCurrentMatch();
                }
              ui.End();
              ui.InsertGap(4, 4);

              // Replace All button
              ui.BeginRow();
                ui.SetID("search_btn_replace_all");
                ui.SetColor(0x3A3A3AFF);
                ui.SetBorder(0x444444FF);
                ui.SetPointerCursor();
                ui.SetPadding(8, 2);
                ui.MediaText("font.ui", "All", 0xCCCCCCFF);
                if (ui.IsClicked()) {
                  window.ReplaceAllMatches();
                }
              ui.End();
            ui.End();
          }

        ui.End();
      ui.End();
    }

}

void PutActionMenu(RedactorWindow &window, UiBuilder &ui)
{
  if (window.action_menu.open) {
    std::string query = window.action_menu.search.buf;
    CommandContext ctx{window};
    auto matching_cmds = window.app->commands.FindMatching(query, ctx);


    auto [out_w, out_h] = window.GetOutputSize();
    F32 viewport_h = (window.scale > 0.0f) ? ((F32)out_h / window.scale) : (F32)out_h;
    F32 max_allowed_h = viewport_h * 0.80f;

    const F32 row_h = 38.0f;
    size_t row_count = 1 + (matching_cmds.empty() ? 1 : matching_cmds.size());
    F32 content_h = (F32)row_count * row_h;
    F32 menu_w = 480.0f;
    F32 menu_h = Math::Min(content_h, max_allowed_h);
    if (menu_h < row_h) menu_h = row_h;

    ActionMenu action_menu(ui, menu_w, menu_h);
    bool exec_trigger = window.action_menu.execute;
    window.action_menu.execute = false;
    bool any_hovered = false;

    window.action_menu.search.Render(ui, "> Search actions...", true);

    if (matching_cmds.empty()) {
      ui.BeginRow();
      ui.SetID("action_menu_no_matches");
      ui.SetPadding(10, 10);
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", "No matching actions", 0x888888FF);
      ui.End();
    } else {
      IZ item_idx = 0;
      for (const auto *cmd : matching_cmds) {
        bool is_sel = (item_idx == window.action_menu.selected);
        if (is_sel) {
          if (auto *elem = window.focus.Get(ui.current->hash)) {
            float target_y = (item_idx == 0) ? 0.0f : (item_idx + 1) * row_h;
            float viewport = elem->rect.h > 0 ? elem->rect.h : menu_h;
            float row_bottom = (item_idx + 2) * row_h;
            if (-elem->scroll.y > target_y) {
              elem->scroll.y = -target_y;
            } else if (-elem->scroll.y + viewport < row_bottom) {
              elem->scroll.y = -(row_bottom - viewport);
            }
          }
        }
        std::string label = cmd->category.empty() ? cmd->title : cmd->category + ": " + cmd->title;
        std::string shortcut = window.Keys().ShortcutText(cmd->id);
        if (!shortcut.empty()) label += " (" + shortcut + ")";
        if (action_menu.PutAction(label, [&window, cmd_id = cmd->id]() {
          CommandContext c{window};
          window.app->commands.Execute(cmd_id, c);
        }, is_sel, exec_trigger)) {
          any_hovered = true;
        }
        item_idx++;
      }
    }

    IZ count = (IZ)matching_cmds.size();
    if (window.action_menu.selected >= count) {
      window.action_menu.selected = count > 0 ? count - 1 : 0;
    }

    window.action_menu.open = action_menu.open;
    window.action_menu.hovered = any_hovered;
    window.action_menu.item_count = count;
  }

  if (window.file_tree_drag.is_dragging && !window.file_tree_drag.drag_path.empty()) {
      ui.BeginRow();
        ui.SetID("dnd_overlay");
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(8, 4);
        ui.SetColor(0x224466DD);
        ui.SetBorder(0x4488FFCC);
        std::string drag_label = "Moving: " + FS::GetFileName(window.file_tree_drag.drag_path);
        if (!window.file_tree_drag.drop_target.empty()) {
          drag_label += " -> " + FS::GetFileName(window.file_tree_drag.drop_target);
        }
        ui.MediaText("font.ui", drag_label, 0xFFFFFFFF);
      ui.End();
    }

    window.DisplayFilePicker(ui);
}

void PutFileSwitcher(RedactorWindow &window, UiBuilder &ui)
{
  if (window.file_switcher.open) {
    std::string query = window.file_switcher.search.buf;
    for (auto &c : query) c = std::tolower(c);

    auto fuzzy_match = [](std::string_view needle, std::string_view text) -> bool {
      if (needle.empty()) return true;
      size_t i = 0;
      for (char c : text) {
        if (std::tolower(c) == needle[i]) {
          i++;
          if (i == needle.size()) return true;
        }
      }
      return false;
    };

    std::string root_prefix = "";
    if (window.file_tree.has_value()) {
      root_prefix = window.file_tree->root_path;
      if (!root_prefix.empty() && root_prefix.back() != '/' && root_prefix.back() != '\\') {
        root_prefix += "/";
      }
    }

    struct SwitcherItem {
      std::string full_path;
      std::string display_name;
    };

    std::vector<SwitcherItem> matching_files;
    for (const auto &full_path : window.file_switcher.indexed_files) {
      std::string rel_path = full_path;
      if (!root_prefix.empty() && rel_path.rfind(root_prefix, 0) == 0) {
        rel_path = rel_path.substr(root_prefix.size());
      }
      if (fuzzy_match(query, rel_path)) {
        matching_files.push_back({ full_path, rel_path });
        if (matching_files.size() >= 50) break;
      }
    }

    auto [out_w, out_h] = window.sdl_renderer ? window.GetOutputSize() : OutputSize{1280, 720};
    F32 max_allowed_h = (F32)(out_h / window.scale) * 0.70f;
    const F32 row_h = 38.0f;
    size_t row_count = 1 + (matching_files.empty() ? 1 : matching_files.size());
    F32 content_h = (F32)row_count * row_h;
    F32 menu_w = 550.0f;
    F32 menu_h = Math::Min(content_h, max_allowed_h);
    if (menu_h < row_h) menu_h = row_h;

    ActionMenu file_menu(ui, menu_w, menu_h);
    bool exec_trigger = window.file_switcher.execute;
    window.file_switcher.execute = false;
    bool any_hovered = false;

    window.file_switcher.search.Render(ui, "Search files by name (Ctrl+P)...", true);

    if (matching_files.empty()) {
      ui.BeginRow();
      ui.SetID("file_switcher_no_matches");
      ui.SetPadding(10, 10);
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", "No matching files", 0x888888FF);
      ui.End();
    } else {
      IZ item_idx = 0;
      for (auto &item : matching_files) {
        bool is_sel = (item_idx == window.file_switcher.selected);
        if (is_sel) {
          if (auto *elem = window.focus.Get(ui.current->hash)) {
            float target_y = (item_idx == 0) ? 0.0f : (item_idx + 1) * row_h;
            float viewport = elem->rect.h > 0 ? elem->rect.h : menu_h;
            float row_bottom = (item_idx + 2) * row_h;
            if (-elem->scroll.y > target_y) {
              elem->scroll.y = -target_y;
            } else if (-elem->scroll.y + viewport < row_bottom) {
              elem->scroll.y = -(row_bottom - viewport);
            }
          }
        }
        std::string target_path = item.full_path;
        if (file_menu.PutAction(item.display_name, [&window, target_path]() {
          OpenFile(window, target_path);
        }, is_sel, exec_trigger)) {
          any_hovered = true;
        }
        item_idx++;
      }
    }

    IZ count = (IZ)matching_files.size();
    if (window.file_switcher.selected >= count) {
      window.file_switcher.selected = count > 0 ? count - 1 : 0;
    }

    window.file_switcher.open = file_menu.open;
    window.file_switcher.hovered = any_hovered;
    window.file_switcher.item_count = count;
  }
}

void PutSymbolPicker(RedactorWindow &window, UiBuilder &ui)
{
  auto &picker = window.symbol_picker;
  if (!picker.open) return;

  // Document symbols are fetched once and filtered here; workspace symbols
  // are already filtered by the server for the query (UpdateSymbolPicker).
  std::string query = picker.search.buf;
  for (auto &c : query) c = std::tolower(c);
  auto fuzzy_match = [](std::string_view needle, std::string_view text) -> bool {
    if (needle.empty()) return true;
    size_t i = 0;
    for (char c : text) {
      if (std::tolower(c) == needle[i]) {
        i++;
        if (i == needle.size()) return true;
      }
    }
    return false;
  };

  const size_t MAX_ROWS = 200;
  std::vector<size_t> matching;
  for (size_t i = 0; i < picker.symbols.size() && matching.size() < MAX_ROWS; i++) {
    if (picker.workspace || fuzzy_match(query, picker.symbols[i].name)) {
      matching.push_back(i);
    }
  }

  std::string root_prefix = "";
  if (window.file_tree.has_value()) {
    root_prefix = window.file_tree->root_path;
    if (!root_prefix.empty() && root_prefix.back() != '/' && root_prefix.back() != '\\') {
      root_prefix += "/";
    }
  }

  std::string status;
  if (!picker.has_server) {
    status = picker.workspace ? "No language server running" : "No language server for this file";
  } else if (matching.empty()) {
    // While the server starts or indexes, an empty list means "not yet".
    status = !picker.server_work.empty() ? "No symbols yet (language server: " + picker.server_work + ")"
             : picker.loading ? "Loading symbols..."
             : "No matching symbols";
  }

  auto [out_w, out_h] = window.sdl_renderer ? window.GetOutputSize() : OutputSize{1280, 720};
  F32 max_allowed_h = (F32)(out_h / window.scale) * 0.70f;
  const F32 row_h = 38.0f;
  size_t row_count = 1 + (matching.empty() ? 1 : matching.size());
  F32 menu_h = Math::Min((F32)row_count * row_h, max_allowed_h);
  if (menu_h < row_h) menu_h = row_h;

  ActionMenu menu(ui, 600.0f, menu_h);
  bool exec_trigger = picker.execute;
  picker.execute = false;
  bool any_hovered = false;
  std::optional<LspSymbol> chosen;

  picker.search.Render(ui, picker.workspace ? "# Search symbols in workspace..." : "@ Search symbols in file...", true);

  if (!status.empty()) {
    ui.BeginRow();
    ui.SetID("symbol_picker_status");
    ui.SetPadding(10, 10);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.MediaText("font.ui", status, 0x888888FF);
    ui.End();
  }

  for (IZ row = 0; row < (IZ)matching.size(); row++) {
    const LspSymbol &sym = picker.symbols[matching[row]];
    bool is_sel = (row == picker.selected);
    if (is_sel) {
      if (auto *elem = window.focus.Get(ui.current->hash)) {
        float target_y = (row == 0) ? 0.0f : (row + 1) * row_h;
        float viewport = elem->rect.h > 0 ? elem->rect.h : menu_h;
        float row_bottom = (row + 2) * row_h;
        if (-elem->scroll.y > target_y) {
          elem->scroll.y = -target_y;
        } else if (-elem->scroll.y + viewport < row_bottom) {
          elem->scroll.y = -(row_bottom - viewport);
        }
      }
    }

    std::string name = (picker.workspace || !query.empty()) ? sym.name : std::string(sym.depth * 2, ' ') + sym.name;
    std::string info = LspSymbolKindName(sym.kind);
    if (picker.workspace) {
      if (!sym.container.empty()) info += "  " + sym.container;
      // Relative to the open folder when inside it; otherwise (system
      // headers, no folder open) just the file name, so the long absolute
      // path doesn't push the useful part out of the row.
      std::string rel_path;
      if (!root_prefix.empty() && sym.path.rfind(root_prefix, 0) == 0) {
        rel_path = sym.path.substr(root_prefix.size());
      } else {
        rel_path = FS::GetFileName(sym.path);
      }
      info += "  " + rel_path + ":" + std::to_string(sym.line + 1);
    } else {
      const std::string &extra = !sym.detail.empty() ? sym.detail : sym.container;
      if (!extra.empty()) info += "  " + extra;
      info += "  :" + std::to_string(sym.line + 1);
    }

    ui.BeginRow();
    ui.SetID(row);
    ui.SetPadding(10, 10);
    ui.SetBorder(0, 0x444444FF, 0, 0);
    ui.SetAlign(0.0, 0.5);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    bool hovered = ui.IsHovered();
    ui.SetPointerCursor();
    ui.SetColor((is_sel || hovered) ? 0x555555FF : 0x333333FF);
    ui.MediaText("font.ui", name, 0xFFFFFFFF);
    ui.InsertGap(12, 12);
    ui.MediaText("font.ui.small", info, 0x999999FF);
    if (ui.IsClicked() || (is_sel && exec_trigger)) {
      chosen = sym;
    }
    ui.End();
    if (hovered) any_hovered = true;
  }

  IZ count = (IZ)matching.size();
  if (picker.selected >= count) {
    picker.selected = count > 0 ? count - 1 : 0;
  }

  picker.open = menu.open && !chosen.has_value();
  picker.hovered = any_hovered;
  picker.item_count = count;
  if (chosen) {
    picker.pending_jump = std::move(chosen);
  }
}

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

// Insert Color: a row of hues, the shades of the picked one, its preview and
// hex, and Insert/Cancel. Enter inserts; Escape or a click outside closes.
void PutColorPicker(RedactorWindow &window, UiBuilder &ui)
{
  auto &picker = window.color_picker;
  if (!picker.open) return;

  // The hex shows the color, unless it's being typed.
  if (!picker.hex.focused) {
    picker.hex.buf = RgbaToHex(picker.color);
    picker.hex_invalid = false;
  }

  bool insert = picker.execute;
  picker.execute = false;
  bool cancel = false;
  bool any_hovered = false;

  ActionMenu menu(ui, 320.0f, 380.0f);
  if (!menu.open) {
    picker.open = false;
    picker.hex.focused = false;
    return;
  }
  UiIdScope scope(ui, "color_picker");

  // Takes the color as the one picked, and shows it in the hex.
  auto pick = [&](HsvColor hsv) {
    picker.hsv = hsv;
    picker.color = HsvToRgba(hsv);
    picker.hex.buf = RgbaToHex(picker.color);
    picker.hex.focused = false;
    picker.hex_invalid = false;
  };

  // A swatch of the grids: true when it's clicked this frame.
  auto swatch = [&](IZ id, Rgba rgba, bool selected) -> bool {
    ui.BeginRow();
    ui.SetID(id);
    ui.SetPointerCursor();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.SetBorder(ExactColor{selected ? 0xFFFFFFFF : rgba});
    ui.SetColor(ExactColor{rgba});
    if (ui.IsHovered()) any_hovered = true;
    bool clicked = ui.IsClicked();
    ui.End();
    return clicked;
  };

  // A button of the bottom row: true when it's clicked this frame.
  auto button = [&](std::string_view id, const char *label, Rgba fill, Rgba hover) -> bool {
    ui.BeginRow();
    ui.SetID(id);
    ui.SetPointerCursor();
    ui.SetPadding(6, 4);
    ui.SetAlign(0.5, 0.5);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    bool hovered = ui.IsHovered();
    if (hovered) any_hovered = true;
    ui.SetColor(hovered ? hover : fill);
    bool clicked = ui.IsClicked();
    ui.MediaText("font.ui", label, 0xFFFFFFFF);
    ui.End();
    return clicked;
  };

  ui.BeginRow();
  ui.SetPadding(10, 8);
  ui.SetDims(ui.DimProp(1), ui.DimAuto());
  ui.MediaText("font.ui", "Insert Color", 0xFFFFFFFF);
  ui.End();

  // Hues, left to right.
  IZ sel_hue = std::clamp((IZ)std::lround(picker.hsv.h / (360.0f / COLOR_PICKER_HUES) - 0.5f), (IZ)0, (IZ)COLOR_PICKER_HUES - 1);
  ui.BeginRow();
  ui.SetPadding(10, 2);
  ui.SetDims(ui.DimProp(1), ui.DimPx(22));
  for (IZ i = 0; i < COLOR_PICKER_HUES; i++) {
    HsvColor hue = {(i + 0.5f) * 360.0f / COLOR_PICKER_HUES, 1, 1};
    if (swatch(1000 + i, HsvToRgba(hue), i == sel_hue)) {
      pick(HsvColor{hue.h, picker.hsv.s, picker.hsv.v});
    }
  }
  ui.End();

  // Shades of that hue: saturation left to right, value top to bottom.
  IZ sel_col = std::clamp((IZ)std::lround(picker.hsv.s * COLOR_PICKER_SHADE_COLS - 0.5f), (IZ)0, (IZ)COLOR_PICKER_SHADE_COLS - 1);
  IZ sel_row = std::clamp((IZ)std::lround((1 - picker.hsv.v) * COLOR_PICKER_SHADE_ROWS - 0.5f), (IZ)0, (IZ)COLOR_PICKER_SHADE_ROWS - 1);
  ui.BeginColumn();
  ui.SetPadding(10, 2);
  ui.SetDims(ui.DimProp(1), ui.DimPx(180));
  for (IZ row = 0; row < COLOR_PICKER_SHADE_ROWS; row++) {
    ui.BeginRow();
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    for (IZ col = 0; col < COLOR_PICKER_SHADE_COLS; col++) {
      HsvColor shade = {picker.hsv.h, (col + 0.5f) / COLOR_PICKER_SHADE_COLS, 1 - (row + 0.5f) / COLOR_PICKER_SHADE_ROWS};
      if (swatch(row * COLOR_PICKER_SHADE_COLS + col, HsvToRgba(shade), col == sel_col && row == sel_row)) {
        pick(shade);
      }
    }
    ui.End();
  }
  ui.End();

  // The picked color, and its hex, which can be typed.
  ui.BeginRow();
  ui.SetPadding(10, 6);
  ui.SetDims(ui.DimProp(1), ui.DimAuto());
  ui.BeginRow();
  ui.SetID("preview");
  ui.SetDims(ui.DimPx(36), ui.DimPx(36));
  ui.SetBorder(ExactColor{0x888888FF});
  ui.SetColor(ExactColor{picker.color});
  ui.End();
  ui.InsertGap(10, 0);
  picker.hex.Render(ui, "#RRGGBB", true);
  ui.End();

  if (picker.hex_invalid) {
    ui.BeginRow();
    ui.SetID("hex_invalid");
    ui.SetPadding(10, 2);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.MediaText("font.ui", "Type a color as #RRGGBB", 0xE0AF68FF);
    ui.End();
  }

  ui.BeginRow();
  ui.SetPadding(10, 8);
  ui.SetDims(ui.DimProp(1), ui.DimAuto());
  cancel = button("cancel", "Cancel (Esc)", 0x333333FF, 0x555555FF);
  ui.InsertGap(8, 0);
  if (button("insert", "Insert (Enter)", 0x1B5E20FF, 0x2E7D32FF)) insert = true;
  ui.End();

  picker.hovered = any_hovered;
  if (cancel) {
    picker.open = false;
    picker.hex.focused = false;
  } else if (insert) {
    if (auto *editor = window.GetEditor()) editor->Insert(RgbaToHex(picker.color));
    picker.open = false;
    picker.hex.focused = false;
  }
}

void PutLspModals(RedactorWindow &window, UiBuilder &ui)
{
  if (window.lsp_rename.open) {
    ui.BeginScreen();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetAlign(0.5f, 0.5f);
      ui.BeginColumn();
        ui.SetBorder(0x556688FF);
        ui.SetColor(0x222222EE);
        ui.SetPadding(20, 20);
        ui.BeginRow();
          ui.MediaText("font.ui", "Rename Symbol (F2):", 0xFFFFFFFF);
        ui.End();
        ui.BeginRow();
          ui.SetColor(0x111111FF);
          ui.SetBorder(0x556688FF);
          ui.SetPadding(5, 5);
          ui.SetDims(ui.DimPx(320), ui.DimAuto());
          window.lsp_rename.new_name_input.Render(ui, "New symbol name...", true);
        ui.End();
      ui.End();
    ui.End();
  }

  if (window.lsp_code_actions.open && !window.lsp_code_actions.actions.empty()) {
    auto *ed = window.GetEditor();
    Rect cursor_rect = ed ? ed->GetCursorRect(window.res.pack) : Rect{0, 0, 0, 0};
    auto [out_w, out_h] = window.sdl_renderer ? window.GetOutputSize() : OutputSize{1280, 720};
    float pad_x = cursor_rect.x / window.scale;
    float pad_y = (cursor_rect.y + cursor_rect.h + 4) / window.scale;
    if (pad_x > ((float)out_w / window.scale) - 340.0f) {
      pad_x = std::max(10.0f, ((float)out_w / window.scale) - 340.0f);
    }
    if (pad_y > ((float)out_h / window.scale) - 200.0f) {
      pad_y = std::max(10.0f, (cursor_rect.y - 150.0f) / window.scale);
    }

    ui.BeginScreen();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetPadding(pad_x, pad_y);
      ui.BeginColumn();
        ui.SetBorder(0x556688FF);
        ui.SetColor(0x222222EE);
        ui.SetPadding(6, 4);
        ui.BeginRow();
          ui.MediaText("font.ui", "Quick Fix / Code Actions:", 0xAAAAFFFF);
        ui.End();
        int i = 0;
        for (auto &action : window.lsp_code_actions.actions) {
          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("code_action_%d", i));
            ui.SetInteractive(true);
            ui.SetPointerCursor();
            ui.SetPadding(4, 3);
            if (i == window.lsp_code_actions.selected || ui.IsHovered()) {
              ui.SetColor(0x334466FF);
            }
            if (ui.IsClicked()) {
              window.ApplyCodeAction(action);
              window.lsp_code_actions.open = false;
            }
            ui.BeginRow();
              std::string prefix = action.kind.empty() ? "[Fix] " : ("[" + action.kind + "] ");
              ui.MediaText("font.code", prefix + action.title, 0xEEEEEEFF);
            ui.End();
          ui.End();
          i++;
        }
      ui.End();
    ui.End();
  }
}

void PutAiEditModal(RedactorWindow &window, UiBuilder &ui)
{
  if (!window.ai_edit.open) return;

  F32 menu_w = 540.0f;
  F32 menu_h = window.ai_edit.show_diff_preview ? 280.0f : 110.0f;

  ActionMenu modal(ui, menu_w, menu_h);
  window.ai_edit.input.Render(ui, "Ask AI to edit code (e.g. 'Add error handling', 'Refactor')...", true);

  if (window.ai_edit.is_generating) {
    ui.BeginRow();
      ui.SetPadding(8, 6);
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", "Generating AI modification...", 0xE0AF68FF);
    ui.End();
  } else if (window.ai_edit.show_diff_preview) {
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetPadding(6, 4);

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.MediaText("font.ui", "AI PROPOSED DIFF (Ctrl+Enter: Apply, Esc: Dismiss)", 0x73DACAFF);
      ui.End();

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPadding(4, 2);
        ui.SetColor(0x223322FF);
        std::string preview_text = window.ai_edit.proposed_code;
        if (preview_text.size() > 200) {
          preview_text = preview_text.substr(0, 197) + "...";
        }
        ui.MediaText("font.code", preview_text, 0x9ECE6AFF);
      ui.End();

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.SetPadding(6, 4);

        // Apply Button
        ui.BeginRow();
          ui.SetID("btn_ai_apply");
          ui.SetPointerCursor();
          ui.SetPadding(6, 4);
          if (ui.IsHovered()) ui.SetColor(0x2E7D32FF); else ui.SetColor(0x1B5E20FF);
          ui.SetBorder(0x4CAF50FF);
          if (ui.IsClicked()) {
            auto *editor = window.GetEditor();
            if (editor) {
              editor->buffer.Remove(window.ai_edit.target_range);
              editor->buffer.Insert(window.ai_edit.target_range.from, window.ai_edit.proposed_code);
              editor->cursor_a = window.ai_edit.target_range.from;
              editor->cursor_b = editor->cursor_a;
            }
            window.ai_edit.open = false;
          }
          ui.MediaText("font.ui", "Apply (Ctrl+Enter)", 0xFFFFFFFF);
        ui.End();

        // Dismiss Button
        ui.BeginRow();
          ui.SetID("btn_ai_dismiss");
          ui.SetPointerCursor();
          ui.SetPadding(6, 4);
          if (ui.IsHovered()) ui.SetColor(0x555555FF); else ui.SetColor(0x333333FF);
          ui.SetBorder(0x777777FF);
          if (ui.IsClicked()) {
            window.ai_edit.open = false;
          }
          ui.MediaText("font.ui", "Dismiss (Esc)", 0xCCCCCCFF);
        ui.End();
      ui.End();
    ui.End();
  } else {
    ui.BeginRow();
      ui.SetPadding(8, 4);
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
      ui.MediaText("font.ui", "Press Enter to run prompt on selection. Esc to cancel.", 0x888888FF);
    ui.End();
  }
}

static void WirePluginModalButtons(DeclarativeWidget &w, RedactorWindow &window, int depth = 0)
{
  if (depth >= DeclarativeUiRenderer::MAX_NESTING_DEPTH) return;
  if (w.kind == WidgetKind::BUTTON) {
    w.on_click = [&window](const std::string &id, const std::string &label) {
      auto dispatch = window.plugin_modal.dispatch_result;
      window.plugin_modal.open = false;
      if (dispatch) dispatch(id, label);
    };
  }
  for (auto &child : w.children) {
    WirePluginModalButtons(child, window, depth + 1);
  }
}

void PutPluginModal(RedactorWindow &window, UiBuilder &ui)
{
  if (!window.plugin_modal.open) return;

  // Render off a copy, not window.plugin_modal.widget directly: a
  // button's on_click (wired below) can call straight back into the
  // plugin, and a common pattern — a multi-step dialog — has that
  // handler call ui::showModal again immediately, which reassigns
  // window.plugin_modal.widget. Rendering the live member would leave
  // this function's still-recursing Render() call holding a reference
  // into a tree that just got replaced out from under it.
  DeclarativeWidget widget_copy = window.plugin_modal.widget;
  WirePluginModalButtons(widget_copy, window);

  ui.BeginScreen();
    ui.SetID("plugin_modal_backdrop");
    ui.SetAlign(0.5, 0.5);
    ui.SetDims(ui.DimProp(1), ui.DimProp(1));
    ui.SetColor(0x00000066);
    if (ui.IsClicked()) {
      window.plugin_modal.open = false;
    }

    DeclarativeUiRenderer::Render(ui, widget_copy, &window.plugin_modal.ui_state);
  ui.End();
}


// A file tree row was pressed and released without dragging: open the file
// or toggle the folder.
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

static void PutPaneTabBar(RedactorWindow &window, UiBuilder &ui, DockNode *leaf)
{
  if (!leaf) return;

  ui.BeginRow();
    // This row never had its own ID: UiBuilder::SetID resets the hash
    // chain to the global seed when a parent's hash is 0 (its "no ID set
    // here" sentinel), which this row's is, since nothing called SetID
    // on it. TabView's own SetID("tab_view") right below inherits that
    // reset — meaning every pane's tab bar hashed identically regardless
    // of which leaf it belonged to, so every tab's select/close/drag
    // FocusElements from every pane collided in the same map slots.
    // Whichever pane rendered last each frame silently won: its rect
    // was what any of the colliding hashes actually pointed at, so only
    // that one pane's tabs (typically the last split created) were ever
    // truly clickable — closing, reordering, and dragging in any other
    // pane looked like it wasn't working, or acted on the wrong pane.
    ui.SetID("pane_tab_bar_" + std::to_string(leaf->id));
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetAlign(0.0f, 0.5f);

    ui.SetBorder(0, 0x444444FF, 0, 0x444444FF);

    TabView tab_view{ui, &window.app->hl};

    int active_editor_index = leaf->editor_index;
    IZ tab_closed = -1;

    for (int tab_pos = 0; tab_pos < (int)leaf->tabs.size(); tab_pos++) {
      int editor_index = leaf->tabs[tab_pos];
      if (editor_index < 0 || editor_index >= (int)window.app->editor_controller.editors.size()) continue;
      auto &editor = window.app->editor_controller.editors[editor_index];

      std::string title = "<scratch>";
      FileIconInfo icon_info = {"img.icons.open_empty", 0xAAAAAAFF};
      if (editor->is_home) {
        title = "Home";
        icon_info = {"img.logo", 0xFFFFFFFF};
      } else if (editor->is_settings) {
        title = "Settings";
        icon_info = {"img.icons.settings", 0xFFFFFFFF};
      } else if (editor->is_keybindings) {
        title = "Keybindings";
        icon_info = {"img.icons.expand", 0xFFFFFFFF};
      } else if (editor->review) {
        title = FS::GetFileName(editor->review->target_path) + " (review)";
        icon_info = {"img.icons.git", 0x28A745FF};
      } else if (editor->is_diff) {
        title = editor->file_target.filename;
        icon_info = {"img.icons.git", 0x88CCFFFF};
      } else if (editor->file_target.is_file) {
        title = FS::GetFileName(editor->file_target.filename);
        icon_info = GetFileIcon(title, false, false);
      } else if (!editor->file_target.filename.empty()) {
        title = editor->file_target.filename;
      }
      if (editor->is_dirty) {
        title += "*";
      }

      bool is_selected = (editor_index == active_editor_index);
      auto action = tab_view.Put(title, is_selected, icon_info.icon_id, icon_info.color);

      window.RegisterContextZone({.zone = RedactorWindow::ContextZone::TAB, .hash = tab_view.last_hash, .exact = true,
                                  .leaf_id = leaf->id, .tab_pos = tab_pos});

      // Record drop zone for drag reordering
      FocusElement *fe = window.focus.Get(tab_view.last_hash);
      if (fe) {
        F32 cx = fe->rect.x + fe->rect.w * 0.5f;
        window.tab_drag.drop_zones.push_back({editor_index, cx, tab_view.last_hash, leaf->id});
      }

      switch (action) {
        case TabView::Action::SELECT:
          if (!window.tab_drag.dragging) {
            window.dock.SelectTab(leaf->id, tab_pos);
          }
          break;
        case TabView::Action::CLOSE:
          if (!window.tab_drag.dragging) {
            tab_closed = tab_pos;
          }
          break;
        case TabView::Action::DRAG_BEGIN:
          if (!window.tab_drag.dragging && !window.tab_drag.pending) {
            window.tab_drag.pending = true;
            window.tab_drag.editor_index = editor_index;
            window.tab_drag.source_position = tab_pos;
            window.tab_drag.source_leaf_id = leaf->id;
            window.tab_drag.start_x = (F32)window.focus.mouse_x;
            window.tab_drag.start_y = (F32)window.focus.mouse_y;
            window.tab_drag.title = title;
          }
          break;
        default:
          break;
      }
    }

    if (tab_closed != -1) {
      // Goes through the same dirty-check + cross-leaf-reference-aware
      // path as Ctrl+W and the context menu's "Close" — calling
      // window.dock.CloseTab directly here (as before) silently discarded
      // unsaved changes and leaked the Editor forever if this was the
      // last tab open on it.
      CloseTab(window, leaf->id, (size_t)tab_closed);
    }
  ui.End();
}

// Above a tab whose file changed on disk under its unsaved changes, or went
// away (see Editor::CheckDisk): what happened, and what to do about it.
static void PutDiskNotice(RedactorWindow &window, UiBuilder &ui, Editor &editor, U64 leaf_id)
{
  bool deleted = editor.disk_notice == Editor::DiskNotice::DELETED;
  ui.BeginRow();
    ui.SetID("disk_notice_" + std::to_string(leaf_id));
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetAlign(0.0f, 0.5f);
    ui.SetPadding(8, 4);
    ui.SetColor(0x4A3A12FF);
    ui.SetBorder(0, 0x7A6020FF, 0, 0);
    ui.MediaText("font.ui", deleted ? "Deleted on disk. Saving creates it again." : "Changed on disk.", 0xF0E0A0FF);
    ui.InsertGap(12, 0);
    if (deleted) {
      if (Button(ui, "Dismiss")) editor.KeepMine();
    } else {
      if (Button(ui, "Reload (discard mine)")) editor.ReloadFromFile();
      ui.InsertGap(6, 0);
      if (Button(ui, "Keep mine")) editor.KeepMine();
      ui.InsertGap(6, 0);
      if (Button(ui, "Compare")) OpenDiskDiff(window, editor);
    }
  ui.End();
}

void PutDockNode(RedactorWindow &window, UiBuilder &ui, DockNode *node)
{
  if (!node) return;

  if (node->IsLeaf()) {
    std::string full_leaf_id = "leaf_" + std::to_string(node->id);
    ui.BeginColumn();
      ui.SetID(full_leaf_id);
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      
      if (!window.app->embed) PutPaneTabBar(window, ui, node);
      Editor *shown = window.app->editor_controller.GetEditorAt(node->editor_index);
      if (shown && shown->disk_notice != Editor::DiskNotice::NONE) PutDiskNotice(window, ui, *shown, node->id);
      
      std::string leaf_id = "editor_" + std::to_string(node->id);
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        
        ui.BeginColumn();
          // Fills the row; the editor (or view) column inside sizes itself
          // as a fraction of this, so an auto-sized wrapper collapses it to 0x0.
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          // The view's own size (the home pane's wide button row) must not
          // push the other pane of a split down to a sliver.
          ui.IgnoreContentSize();
          int ei = node->editor_index;
          Editor *editor = window.app->editor_controller.GetEditorAt(ei);
          if (!editor || (editor->is_home)) {
            window.home_view.Draw(window, ui);
          } else if (editor->is_settings) {
            window.settings_view.Draw(window, ui);
          } else if (editor->is_keybindings) {
            window.keybindings_view.Draw(window, ui);
          } else if (editor->is_extension_detail) {
            // Rendered, not an editor: no leaf_id element, so the (empty,
            // read-only) Editor behind the tab is never laid out or drawn.
            F32 width = node->computed_rect.w > 0 ? node->computed_rect.w / window.scale : 800.0f;
            window.extension_view.Draw(window, ui, *editor, width);
          } else {
            // Normal editor
            ui.BeginColumn();
              ui.SetID(leaf_id);
              ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
              ui.SetColor(ExactColor{window.app->hl.GetOr(window.app->hl.Map("editor.background"), {0x222222FF}).color});
            ui.End();
          }
        ui.End();

        // No minimap for tabular data (CSV files, SQL results): it is a wall of grey bars there.
        // Nor over a rendered markdown view: it maps the source text.
        if (editor && !editor->IsSpecialTab() && !editor->is_table && !editor->show_preview && !editor->is_image && window.minimap.show) {
          std::string minimap_id = "minimap_" + std::to_string(node->id);
          ui.BeginColumn();
            ui.SetID(minimap_id);
            ui.SetDims(ui.DimPx(80), ui.DimProp(1.0f));
            ui.SetColor(ExactColor{window.app->hl.GetOr(window.app->hl.Map("editor.background"), {0x222222FF}).color});
          ui.End();
        }
      ui.End();
    ui.End();
    return;
  }

  if (node->split == DockSplitDirection::HORIZONTAL) {
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

      ui.BeginRow();
        ui.SetDims(ui.DimProp(node->ratio), ui.DimProp(1.0f));
        ui.IgnoreContentSize();
        PutDockNode(window, ui, node->first.get());
      ui.End();

      // Divider
      std::string div_id = "divider_" + std::to_string(node->id);
      ui.BeginRow();
        ui.SetID(div_id);
        ui.SetDims(ui.DimPx(4), ui.DimProp(1.0f));
        ui.SetColor(0x444444FF);
      ui.End();

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f - node->ratio), ui.DimProp(1.0f));
        ui.IgnoreContentSize();
        PutDockNode(window, ui, node->second.get());
      ui.End();
    ui.End();
  } else if (node->split == DockSplitDirection::VERTICAL) {
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(node->ratio));
        ui.IgnoreContentSize();
        PutDockNode(window, ui, node->first.get());
      ui.End();

      // Divider
      std::string div_id = "divider_" + std::to_string(node->id);
      ui.BeginColumn();
        ui.SetID(div_id);
        ui.SetDims(ui.DimProp(1.0f), ui.DimPx(4));
        ui.SetColor(0x444444FF);
      ui.End();

      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f - node->ratio));
        ui.IgnoreContentSize();
        PutDockNode(window, ui, node->second.get());
      ui.End();
    ui.End();
  }
}



