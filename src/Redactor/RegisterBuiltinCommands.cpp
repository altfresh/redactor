#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "TextEngine/Diff.hpp"
#include "TextEngine/DiffVis.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/FS.hpp"

// Forward declarations of helpers in Redactor.cpp
// Forward declarations removed - these functions are defined in RedactorWindow.cpp
// and are in the same amalgam compilation unit

// `when` for the shortcuts of commands on the editor's text: they're left to
// the terminal or a text field that has the keyboard (undo's Ctrl+Z there is
// not the editor's).
static bool _EditorHasKeys(const CommandContext &ctx)
{
  // A table takes its own keys (and an open cell editor must get Ctrl+Z, F2,
  // Enter): the text editor's commands don't apply to it.
  return ctx.window && ctx.window->EditorHasKeys() && !ctx.window->GetEditor()->table_view;
}

void RegisterBuiltinCommands(RedactorApp &app)
{
  auto &reg = app.commands;

  // 1. File & Workbench Commands
  reg.Register({
    .id = "workbench.action.newFile",
    .title = "New File",
    .category = "File",
    .default_shortcut = "Ctrl+N",
    .execute = [](CommandContext &ctx) {
      OpenFile(*ctx.window, "");
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.openFile",
    .title = "Open File...",
    .category = "File",
    .default_shortcut = "Ctrl+O",
    .execute = [](CommandContext &ctx) {
      ctx.window->OpenFileDialog();
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.openFolder",
    .title = "Open Folder...",
    .category = "File",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      OpenFolderDialog(*ctx.window);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.openFilePicker",
    .title = "Open File (Built-in Picker)...",
    .category = "File",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->OpenFilePicker(FilePickerMode::OPEN_FILE);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.openFolderPicker",
    .title = "Open Folder (Built-in Picker)...",
    .category = "File",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->OpenFilePicker(FilePickerMode::OPEN_FOLDER);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.openHome",
    .title = "Open Home View",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->editor_controller.OpenSpecialEditor(*ctx.window->app->lsp_service, ctx.window->app->hl, SpecialEditorKind::HOME);
      auto &editors = ctx.window->app->editor_controller.editors;
      for (int i = 0; i < (int)editors.size(); i++) {
        if (editors[i]->is_home) { EnsureEditorInTabs(*ctx.window, i); break; }
      }
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.saveSession",
    .title = "Save Workspace Session",
    .category = "Session",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (!ctx.window) return false;
      auto data = CaptureSession(*ctx.window);
      return ctx.window->app->session_storage.SaveSession(data);
    }
  });

  reg.Register({
    .id = "workbench.action.restoreLatestSession",
    .title = "Restore Latest Workspace Session",
    .category = "Session",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (!ctx.window) return false;
      std::string ws_path = "";
      if (ctx.window->file_tree.has_value() && ctx.window->file_tree->GetRoot()) {
        ws_path = ctx.window->file_tree->GetRoot()->path.string();
      }
      auto list = ctx.window->app->session_storage.ListSessions(ws_path, 1);
      if (list.empty()) {
        list = ctx.window->app->session_storage.ListSessions("", 1);
      }
      if (list.empty()) return false;
      auto session = ctx.window->app->session_storage.LoadSession(list[0].id);
      if (!session.has_value()) return false;
      return RestoreSession(*ctx.window, *session);
    }
  });

  reg.Register({
    .id = "workbench.action.openSettings",
    .title = "Open Settings",
    .category = "Preferences",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->editor_controller.OpenSpecialEditor(*ctx.window->app->lsp_service, ctx.window->app->hl, SpecialEditorKind::SETTINGS);
      auto &editors = ctx.window->app->editor_controller.editors;
      for (int i = 0; i < (int)editors.size(); i++) {
        if (editors[i]->is_settings) { EnsureEditorInTabs(*ctx.window, i); break; }
      }
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.openKeybindings",
    .title = "Open Keyboard Shortcuts",
    .category = "Preferences",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->editor_controller.OpenSpecialEditor(*ctx.window->app->lsp_service, ctx.window->app->hl, SpecialEditorKind::KEYBINDINGS);
      auto &editors = ctx.window->app->editor_controller.editors;
      for (int i = 0; i < (int)editors.size(); i++) {
        if (editors[i]->is_keybindings) { EnsureEditorInTabs(*ctx.window, i); break; }
      }
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.saveFile",
    .title = "Save File",
    .category = "File",
    .default_shortcut = "Ctrl+S",
    .execute = [](CommandContext &ctx) {
      SaveFile(*ctx.window);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.saveFileAs",
    .title = "Save As...",
    .category = "File",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      SaveFileDialog(*ctx.window);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.closeTab",
    .title = "Close Active Tab",
    .category = "View",
    .default_shortcut = "Ctrl+W",
    .execute = [](CommandContext &ctx) {
      auto *leaf = ctx.window->dock.GetActiveLeaf();
      if (leaf && leaf->editor_index >= 0) {
        CloseTab(*ctx.window, leaf->id, leaf->active_tab_index);
      }
      return true;
    }
  });

#ifndef REDACTOR_WEB  // quitting would leave a dead page in a browser
  reg.Register({
    .id = "workbench.action.exit",
    .title = "Exit Redactor",
    .category = "File",
    .default_shortcut = "Ctrl+Q",
    .execute = [](CommandContext &ctx) {
      RequestCloseWindow(*ctx.window);
      return true;
    }
  });
#endif

  // 2. Layout & UI Commands
  reg.Register({
    .id = "workbench.action.toggleSidebar",
    .title = "Toggle Primary Sidebar",
    .category = "View",
    .default_shortcut = "Ctrl+B",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = !ctx.window->layout.show_sidebar;
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.toggleTerminal",
    .title = "Toggle Integrated Terminal",
    .category = "Terminal",
    .default_shortcut = "Ctrl+`",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_term = !ctx.window->layout.show_term;
      return true;
    },
    .in_terminal = true,
  });

  reg.Register({
    .id = "workbench.action.newTerminal",
    .title = "New Terminal Tab",
    .category = "Terminal",
    .default_shortcut = "Ctrl+Shift+T",
    .execute = [](CommandContext &ctx) {
      ctx.window->FocusTerminal(ctx.window->CreateTerminal());
      return true;
    },
    .in_terminal = true,
  });

  reg.Register({
    .id = "workbench.action.closeTerminal",
    .title = "Close Active Terminal Tab",
    .category = "Terminal",
    .default_shortcut = "Ctrl+Shift+W",
    .execute = [](CommandContext &ctx) {
      ctx.window->CloseTerminal(ctx.window->active_terminal_idx);
      return true;
    },
    .when = [](const CommandContext &ctx) { return ctx.window->TerminalHasKeys(); },
    .in_terminal = true,
  });

  reg.Register({
    .id = "workbench.action.splitTerminal",
    .title = "Terminal: Split View (Side by Side)",
    .category = "Terminal",
    .default_shortcut = "Ctrl+Shift+5",
    .execute = [](CommandContext &ctx) {
      ctx.window->ToggleSplitTerminal();
      return true;
    },
    .in_terminal = true,
  });

  reg.Register({
    .id = "workbench.action.toggleFuzzySwitcher",
    .title = "Switch File (Fuzzy Finder)",
    .category = "Navigation",
    .default_shortcut = "Ctrl+P",
    .execute = [](CommandContext &ctx) {
      RedactorWindow &window = *ctx.window;
      auto &switcher = window.file_switcher;
      switcher.open = !switcher.open;
      if (!switcher.open) return true;
      window.action_menu.open = false;
      window.symbol_picker.open = false;
      switcher.selected = 0;
      switcher.execute = false;
      switcher.search.buf.clear();
      switcher.search.cursor = 0;
      switcher.search.focused = true;
      switcher.indexed_files.clear();
      if (window.file_tree.has_value()) {
        for (const auto &node : window.file_tree->nodes) {
          if (!node.is_directory) switcher.indexed_files.push_back(node.path.string());
        }
      }
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.commandPalette",
    .title = "Command Palette",
    .category = "View",
    .default_shortcut = "Ctrl+Shift+P",
    .execute = [](CommandContext &ctx) {
      RedactorWindow &window = *ctx.window;
      auto &menu = window.action_menu;
      menu.open = !menu.open;
      if (!menu.open) return true;
      window.file_switcher.open = false;
      window.symbol_picker.open = false;
      menu.selected = 0;
      menu.execute = false;
      menu.search.buf.clear();
      menu.search.cursor = 0;
      menu.search.focused = true;
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.gotoSymbol",
    .title = "Go to Symbol in Editor",
    .category = "Navigation",
    .default_shortcut = "Ctrl+Shift+O",
    .execute = [](CommandContext &ctx) {
      ctx.window->OpenSymbolPicker(false);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.showAllSymbols",
    .title = "Go to Symbol in Workspace",
    .category = "Navigation",
    .default_shortcut = "Ctrl+T",
    .execute = [](CommandContext &ctx) {
      ctx.window->OpenSymbolPicker(true);
      return true;
    }
  });

  reg.Register({
    .id = "outline.focus",
    .title = "Focus on Outline View",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::OUTLINE;
      return true;
    }
  });

  reg.Register({
    .id = "editor.action.insertColor",
    .title = "Insert Color...",
    .category = "Edit",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->OpenColorPicker();
      return true;
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->table_view;
    }
  });

  reg.Register({
    .id = "workbench.action.toggleMinimap",
    .title = "Toggle Editor Minimap",
    .category = "View",
    .default_shortcut = "Ctrl+M",
    .execute = [](CommandContext &ctx) {
      ctx.window->minimap.show = !ctx.window->minimap.show;
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.zoomIn",
    .title = "Zoom In",
    .category = "View",
    .default_shortcut = "Ctrl+=, Ctrl+Shift+=",
    .execute = [](CommandContext &ctx) {
      ctx.window->SetUiScale(ctx.window->app->config.ui_scale + 0.1f);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.zoomOut",
    .title = "Zoom Out",
    .category = "View",
    .default_shortcut = "Ctrl+-",
    .execute = [](CommandContext &ctx) {
      ctx.window->SetUiScale(ctx.window->app->config.ui_scale - 0.1f);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.zoomReset",
    .title = "Reset Zoom",
    .category = "View",
    .default_shortcut = "Ctrl+0",
    .execute = [](CommandContext &ctx) {
      ctx.window->SetUiScale(1.0f);
      return true;
    }
  });

  reg.Register({
    .id = "terminal.action.zoomIn",
    .title = "Terminal: Zoom In",
    .category = "Terminal",
    .execute = [](CommandContext &ctx) {
      ctx.window->terminal_font_scale = Math::Clamp(ctx.window->terminal_font_scale + 0.1f, 0.25f, 4.0f);
      return true;
    },
    .in_terminal = true,
  });

  reg.Register({
    .id = "terminal.action.zoomOut",
    .title = "Terminal: Zoom Out",
    .category = "Terminal",
    .execute = [](CommandContext &ctx) {
      ctx.window->terminal_font_scale = Math::Clamp(ctx.window->terminal_font_scale - 0.1f, 0.25f, 4.0f);
      return true;
    },
    .in_terminal = true,
  });

  reg.Register({
    .id = "terminal.action.zoomReset",
    .title = "Terminal: Reset Zoom",
    .category = "Terminal",
    .execute = [](CommandContext &ctx) {
      ctx.window->terminal_font_scale = 1.0f;
      return true;
    },
    .in_terminal = true,
  });

  reg.Register({
    .id = "fileTree.action.zoomIn",
    .title = "File Tree: Zoom In",
    .category = "View",
    .execute = [](CommandContext &ctx) {
      F32 cur = ctx.window->GetSidebarZoom(SidebarViewKind::FILE_TREE);
      ctx.window->SetSidebarZoom(SidebarViewKind::FILE_TREE, cur + 0.1f);
      return true;
    }
  });

  reg.Register({
    .id = "fileTree.action.zoomOut",
    .title = "File Tree: Zoom Out",
    .category = "View",
    .execute = [](CommandContext &ctx) {
      F32 cur = ctx.window->GetSidebarZoom(SidebarViewKind::FILE_TREE);
      ctx.window->SetSidebarZoom(SidebarViewKind::FILE_TREE, cur - 0.1f);
      return true;
    }
  });

  reg.Register({
    .id = "fileTree.action.zoomReset",
    .title = "File Tree: Reset Zoom",
    .category = "View",
    .execute = [](CommandContext &ctx) {
      ctx.window->SetSidebarZoom(SidebarViewKind::FILE_TREE, 1.0f);
      return true;
    }
  });

  reg.Register({
    .id = "sidebar.action.zoomIn",
    .title = "Sidebar: Zoom In",
    .category = "View",
    .execute = [](CommandContext &ctx) {
      F32 cur = ctx.window->GetSidebarZoom(ctx.window->sidebar_view);
      ctx.window->SetSidebarZoom(ctx.window->sidebar_view, cur + 0.1f);
      return true;
    }
  });

  reg.Register({
    .id = "sidebar.action.zoomOut",
    .title = "Sidebar: Zoom Out",
    .category = "View",
    .execute = [](CommandContext &ctx) {
      F32 cur = ctx.window->GetSidebarZoom(ctx.window->sidebar_view);
      ctx.window->SetSidebarZoom(ctx.window->sidebar_view, cur - 0.1f);
      return true;
    }
  });

  reg.Register({
    .id = "sidebar.action.zoomReset",
    .title = "Sidebar: Reset Zoom",
    .category = "View",
    .execute = [](CommandContext &ctx) {
      ctx.window->SetSidebarZoom(ctx.window->sidebar_view, 1.0f);
      return true;
    }
  });

  reg.Register({
    .id = "editor.action.fontZoomIn",
    .title = "Editor: Zoom In",
    .category = "View",
    .execute = [](CommandContext &ctx) {
      ctx.window->font_scale = Math::Clamp(ctx.window->font_scale + 0.1f, 0.25f, 4.0f);
      return true;
    }
  });

  reg.Register({
    .id = "editor.action.fontZoomOut",
    .title = "Editor: Zoom Out",
    .category = "View",
    .execute = [](CommandContext &ctx) {
      ctx.window->font_scale = Math::Clamp(ctx.window->font_scale - 0.1f, 0.25f, 4.0f);
      return true;
    }
  });

  reg.Register({
    .id = "editor.action.fontZoomReset",
    .title = "Editor: Reset Zoom",
    .category = "View",
    .execute = [](CommandContext &ctx) {
      ctx.window->font_scale = 1.0f;
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.toggleAccessoryBar",
    .title = "View: Toggle Virtual Accessory Bar",
    .category = "View",
    .execute = [](CommandContext &ctx) {
      if (ctx.window) {
        ctx.window->ToggleAccessoryBar();
        return true;
      }
      return false;
    }
  });

  // Through the active pane's tabs, wrapping around.
  for (bool next : {true, false}) {
    reg.Register({
      .id = next ? "workbench.action.nextTab" : "workbench.action.previousTab",
      .title = next ? "Next Tab" : "Previous Tab",
      .category = "View",
      .default_shortcut = next ? "Ctrl+Tab, Ctrl+PageDown" : "Ctrl+Shift+Tab, Ctrl+PageUp",
      .execute = [next](CommandContext &ctx) {
        DockNode *leaf = ctx.window->dock.GetActiveLeaf();
        if (!leaf || leaf->tabs.empty()) return false;
        int count = (int)leaf->tabs.size();
        int pos = (leaf->active_tab_index + (next ? 1 : count - 1)) % count;
        ctx.window->dock.SelectTab(leaf->id, pos);
        return true;
      }
    });
  }

  reg.Register({
    .id = "editor.action.toggleWordWrap",
    .title = "Toggle Word Wrap",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (auto *editor = ctx.window->GetEditor()) {
        editor->word_wrap = !editor->word_wrap;
        editor->target_scroll_x = 0;
        editor->view.scroll_x = 0;
        editor->target_scroll = 0;
        editor->view.scroll = 0;
      }
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.splitEditorRight",
    .title = "Split Editor Right",
    .category = "View",
    .default_shortcut = "Ctrl+\\",
    .execute = [](CommandContext &ctx) {
      auto &dock = ctx.window->dock;
      return dock.Split(dock.active_leaf_id, DockSplitDirection::HORIZONTAL);
    }
  });

  reg.Register({
    .id = "workbench.action.splitEditorDown",
    .title = "Split Editor Down",
    .category = "View",
    .default_shortcut = "Ctrl+K Ctrl+\\",
    .execute = [](CommandContext &ctx) {
      auto &dock = ctx.window->dock;
      return dock.Split(dock.active_leaf_id, DockSplitDirection::VERTICAL);
    }
  });

  reg.Register({
    .id = "workbench.action.closeActiveSplit",
    .title = "Close Active Split Pane",
    .category = "View",
    .default_shortcut = "Ctrl+K Ctrl+W",
    .execute = [](CommandContext &ctx) {
      return ctx.window->dock.CloseLeaf(ctx.window->dock.active_leaf_id);
    }
  });

  reg.Register({
    .id = "workbench.action.toggleVimMode",
    .title = "Toggle Vim Mode",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->config.vim_mode = !ctx.window->app->config.vim_mode;
      for (auto &ed : ctx.window->app->editor_controller.editors) {
        ed->vim_mode = ctx.window->app->config.vim_mode;
      }
      ctx.window->app->SaveConfig();
      return true;
    }
  });


  reg.Register({
    .id = "workbench.action.focusNextSplit",
    .title = "Focus Next Split Pane",
    .category = "View",
    .default_shortcut = "Ctrl+K Ctrl+Right",
    .execute = [](CommandContext &ctx) {
      auto leaves = ctx.window->dock.GetAllLeaves();
      if (leaves.size() <= 1) return false;
      for (size_t i = 0; i < leaves.size(); i++) {
        if (leaves[i]->id == ctx.window->dock.active_leaf_id) {
          size_t next_idx = (i + 1) % leaves.size();
          ctx.window->dock.active_leaf_id = leaves[next_idx]->id;
          return true;
        }
      }
      return false;
    }
  });

  reg.Register({
    .id = "workbench.action.focusPrevSplit",
    .title = "Focus Previous Split Pane",
    .category = "View",
    .default_shortcut = "Ctrl+K Ctrl+Left",
    .execute = [](CommandContext &ctx) {
      auto leaves = ctx.window->dock.GetAllLeaves();
      if (leaves.size() <= 1) return false;
      for (size_t i = 0; i < leaves.size(); i++) {
        if (leaves[i]->id == ctx.window->dock.active_leaf_id) {
          size_t prev_idx = (i + leaves.size() - 1) % leaves.size();
          ctx.window->dock.active_leaf_id = leaves[prev_idx]->id;
          return true;
        }
      }
      return false;
    }
  });

  // 3. Git & Search Commands
  reg.Register({
    .id = "git.openSidebar",
    .title = "Open Source Control Sidebar",
    .category = "Git",
    .default_shortcut = "Ctrl+Shift+G",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::GIT;
      return true;
    }
  });

  reg.Register({
    .id = "pr.openSidebar",
    .title = "Open Pull Requests Sidebar",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::PULLS;
      return true;
    }
  });

  reg.Register({
    .id = "git.stageAll",
    .title = "Stage All Changes",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      std::string search_dir = GetProjectRoot(*ctx.window);
      auto repo = GitService::DetectRepo(search_dir);
      if (repo.has_value()) {
        GitService::StageAll(*repo);
        ctx.window->RefreshGitInfo(*repo, true);
      }
      return true;
    }
  });

  reg.Register({
    .id = "git.revertCurrentFile",
    .title = "Revert Current File Changes",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      if (!editor || !editor->file_target.is_file || editor->file_target.filename.empty() || editor->is_diff) {
        return false;
      }
      std::string search_dir = GetProjectRoot(*ctx.window);
      auto repo = GitService::DetectRepo(search_dir);
      if (!repo.has_value()) {
        repo = GitService::DetectRepo(std::filesystem::path(editor->file_target.filename).parent_path().string());
      }
      if (repo.has_value()) {
        std::error_code ec;
        std::filesystem::path file_abs = std::filesystem::absolute(editor->file_target.filename, ec);
        std::filesystem::path repo_abs = std::filesystem::absolute(*repo, ec);
        std::filesystem::path rel = std::filesystem::relative(file_abs, repo_abs, ec);
        if (!rel.empty() && GitService::RevertFile(*repo, rel.string())) {
          editor->ReloadFromFile();
          ctx.window->RefreshGitInfo(*repo, true, true);
          return true;
        }
      }
      return false;
    }
  });

  reg.Register({
    .id = "git.fetch",
    .title = "Git: Fetch",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (ctx.window) {
        ctx.window->AsyncGitFetch();
        return true;
      }
      return false;
    }
  });

  reg.Register({
    .id = "git.pull",
    .title = "Git: Pull",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (ctx.window) {
        ctx.window->AsyncGitPull();
        return true;
      }
      return false;
    }
  });

  reg.Register({
    .id = "git.push",
    .title = "Git: Push",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (ctx.window) {
        ctx.window->AsyncGitPush();
        return true;
      }
      return false;
    }
  });

  reg.Register({
    .id = "git.stash",
    .title = "Git: Stash Changes",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (ctx.window) {
        ctx.window->GitStash();
        return true;
      }
      return false;
    }
  });

  reg.Register({
    .id = "git.stashPop",
    .title = "Git: Pop Latest Stash",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (ctx.window) {
        ctx.window->GitStashPop();
        return true;
      }
      return false;
    }
  });

  reg.Register({
    .id = "editor.action.viewDiff",
    .title = "View File Diff (Changes vs Disk)",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      if (editor && editor->file_target.is_file && !editor->file_target.filename.empty()) {
        auto disk_content = FS::ReadRawFileString(editor->file_target.filename);
        if (disk_content.has_value()) {
          std::string current_content = editor->buffer.GetRange(editor->buffer.GetWholeRange());
          std::string diff_str = DiffComputeUnified(*disk_content, current_content,
            editor->file_target.filename + " (disk)",
            editor->file_target.filename + " (working)");
          if (diff_str.empty()) {
            ctx.window->error_view.Error("Diff", "No differences found between buffer and disk file.");
          } else {
            try {
              auto diff = DiffParse(diff_str);
              auto [buf, ds] = DiffVisualize(diff);
              OpenDiffEditor(*ctx.window, std::move(buf), std::move(ds), editor->file_target.filename);
            } catch (const std::exception &e) {
              ctx.window->error_view.Error("Diff Error", e.what());
            }
          }
        }
      }
      return true;
    }
  });

  // Resolving hunks — merge conflicts, or the changes in a review tab — at
  // the cursor in the active editor (see Editor::ResolveHunkAtCursor). For a
  // review, "current" is the original and "incoming" Claude's proposal. The
  // ids keep their merge.* names so existing keybindings still apply.
  reg.Register({
    .id = "merge.acceptCurrent",
    .title = "Accept Current Change",
    .category = "Git",
    .default_shortcut = "Ctrl+Alt+1",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->ResolveHunkAtCursor(HunkChoice::CURRENT);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.acceptIncoming",
    .title = "Accept Incoming Change",
    .category = "Git",
    .default_shortcut = "Ctrl+Alt+2",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->ResolveHunkAtCursor(HunkChoice::INCOMING);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.acceptBoth",
    .title = "Accept Both Changes",
    .category = "Git",
    .default_shortcut = "Ctrl+Alt+3",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->ResolveHunkAtCursor(HunkChoice::BOTH);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.nextConflict",
    .title = "Next Change",
    .category = "Git",
    .default_shortcut = "F7",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->JumpToHunk(true);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.previousConflict",
    .title = "Previous Change",
    .category = "Git",
    .default_shortcut = "Shift+F7",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->JumpToHunk(false);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.openMergeEditor",
    .title = "Toggle 3-Pane Merge Editor",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      if (!editor) return false;
      if (editor->merge_view) {
        editor->CloseMergeView();
        return true;
      }
      return editor->OpenMergeView(ctx.window->app->ext_registry);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && (editor->merge_view || !editor->Hunks().empty());
    }
  });

  reg.Register({
    .id = "merge.acceptAllCurrent",
    .title = "Accept All Current Changes",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->ResolveAllHunks(HunkChoice::CURRENT);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.acceptAllIncoming",
    .title = "Accept All Incoming Changes",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->ResolveAllHunks(HunkChoice::INCOMING);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  // Finishing a review tab (Claude's openDiff) — see Editor::StartReview.
  reg.Register({
    .id = "review.save",
    .title = "Review: Accept Remaining and Save",
    .category = "Claude",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->review && editor->FinishReview(true);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->review && true;
    }
  });

  reg.Register({
    .id = "review.discard",
    .title = "Review: Discard Proposed Changes",
    .category = "Claude",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->review && editor->FinishReview(false);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->review && true;
    }
  });

  reg.Register({
    .id = "workbench.action.searchInFiles",
    .title = "Search in Files",
    .category = "Search",
    .default_shortcut = "Ctrl+Shift+F",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::SEARCH;
      ctx.window->search_view.query_input.focused = true;
      ctx.window->search_view.path_input.focused = false;
      if (ctx.window->search_view.path_input.buf.empty()) {
        ctx.window->search_view.path_input.buf = GetProjectRoot(*ctx.window);
      }
      return true;
    }
  });

  reg.Register({
    .id = "agent.open",
    .title = "Open Agent",
    .category = "Agent",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::AGENT;
      ctx.window->ActiveAgentView().prompt_input.focused = true;
      if (Editor *ed = ctx.window->GetEditor()) ed->is_focused = false;
      return true;
    }
  });

  // From the editor: put the file or selection in the Agent panel's next prompt.
  for (bool selection : {false, true}) {
    reg.Register({
      .id = selection ? "agent.addSelection" : "agent.addFile",
      .title = selection ? "Add Selection to Prompt" : "Add File to Prompt",
      .category = "Agent",
      .execute = [selection](CommandContext &ctx) {
        RedactorWindow &window = *ctx.window;
        bool added = selection ? window.ActiveAgentView().AddSelection(window) : window.ActiveAgentView().AddCurrentFile(window);
        if (!added) return false;
        window.layout.show_sidebar = true;
        window.layout.show_sidebar_panel = true;
        window.sidebar_view = SidebarViewKind::AGENT;
        window.ActiveAgentView().prompt_input.focused = true;
        if (Editor *ed = window.GetEditor()) ed->is_focused = false;
        return true;
      }
    });
  }

  reg.Register({
    .id = "agent.newSession",
    .title = "New Session",
    .category = "Agent",
    .execute = [](CommandContext &ctx) {
      if (!NewAgentView(*ctx.window)) StartAgent(*ctx.window);
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::AGENT;
      ctx.window->ActiveAgentView().prompt_input.focused = true;
      return true;
    }
  });

  reg.Register({
    .id = "agent.stop",
    .title = "Stop",
    .category = "Agent",
    .execute = [](CommandContext &ctx) {
      if (AcpClient *agent = ctx.window->ActiveAgentView().client.get()) agent->Cancel();
      return true;
    },
    .is_enabled = [](const CommandContext &ctx) {
      if (!ctx.window || ctx.window->agent_views.empty()) return false;
      AcpClient *agent = ctx.window->ActiveAgentView().client.get();
      return agent && agent->IsBusy();
    }
  });

  // 4. Editor & LSP Commands
  reg.Register({
    .id = "editor.action.find",
    .title = "Find in File",
    .category = "Editor",
    .default_shortcut = "Ctrl+F",
    .execute = [](CommandContext &ctx) {
      ctx.window->ShowFind(false);
      return true;
    }
  });

  reg.Register({
    .id = "editor.action.replace",
    .title = "Find and Replace",
    .category = "Editor",
    .default_shortcut = "Ctrl+H",
    .execute = [](CommandContext &ctx) {
      ctx.window->ShowFind(true);
      return true;
    }
  });

  reg.Register({
    .id = "editor.action.undo",
    .title = "Undo",
    .category = "Editor",
    .default_shortcut = "Ctrl+Z",
    .execute = [](CommandContext &ctx) {
      Editor *ed = ctx.window->GetEditor();
      if (!ed) return false;
      ed->Undo();
      return true;
    },
    .when = _EditorHasKeys,
  });

  reg.Register({
    .id = "editor.action.redo",
    .title = "Redo",
    .category = "Editor",
    .default_shortcut = "Ctrl+Shift+Z, Ctrl+Y",
    .execute = [](CommandContext &ctx) {
      Editor *ed = ctx.window->GetEditor();
      if (!ed) return false;
      ed->Redo();
      return true;
    },
    .when = _EditorHasKeys,
  });

  reg.Register({
    .id = "editor.action.format",
    .title = "Format Document",
    .category = "LSP",
    .default_shortcut = "Shift+Alt+F",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.window->GetEditor()) {
        ed->RequestFormatting();
        return true;
      }
      return false;
    },
    .when = _EditorHasKeys,
  });

  reg.Register({
    .id = "editor.action.hover",
    .title = "Show Hover Information",
    .category = "LSP",
    .default_shortcut = "Ctrl+K Ctrl+I",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.window->GetEditor()) {
        if (ed->show_hover) ed->show_hover = false;
        else ed->RequestHover();
        return true;
      }
      return false;
    },
    .when = _EditorHasKeys,
  });

  reg.Register({
    .id = "editor.action.signatureHelp",
    .title = "Trigger Parameter Hints / Signature Help",
    .category = "LSP",
    .default_shortcut = "Ctrl+Shift+Space",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.window->GetEditor()) {
        ed->RequestSignatureHelp();
        return true;
      }
      return false;
    },
    .when = _EditorHasKeys,
  });

  reg.Register({
    .id = "editor.action.goToDefinition",
    .title = "Go to Definition",
    .category = "LSP",
    .default_shortcut = "F12",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.window->GetEditor()) {
        ed->RequestDefinition();
        return true;
      }
      return false;
    },
    .when = _EditorHasKeys,
  });
  reg.Register({
    .id = "editor.action.goToDeclaration",
    .title = "Go to Declaration",
    .category = "LSP",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.window->GetEditor()) {
        ed->RequestDeclaration();
        return true;
      }
      return false;
    },
    .when = _EditorHasKeys,
  });
  reg.Register({
    .id = "editor.action.goToImplementation",
    .title = "Go to Implementation",
    .category = "LSP",
    .default_shortcut = "Ctrl+F12",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.window->GetEditor()) {
        ed->RequestImplementation();
        return true;
      }
      return false;
    },
    .when = _EditorHasKeys,
  });
  reg.Register({
    .id = "editor.action.goToTypeDefinition",
    .title = "Go to Type Definition",
    .category = "LSP",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.window->GetEditor()) {
        ed->RequestTypeDefinition();
        return true;
      }
      return false;
    },
    .when = _EditorHasKeys,
  });

  reg.Register({
    .id = "editor.action.findReferences",
    .title = "Find All References",
    .category = "LSP",
    .default_shortcut = "Shift+F12",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.window->GetEditor()) {
        ed->RequestReferences();
        return true;
      }
      return false;
    },
    .when = _EditorHasKeys,
  });

  reg.Register({
    .id = "editor.action.rename",
    .title = "Rename Symbol",
    .category = "LSP",
    .default_shortcut = "F2",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.window->GetEditor()) {
        ctx.window->lsp_rename.open = true;
        std::string word = ed->GetWordAtCursor();
        ctx.window->lsp_rename.new_name_input.buf = word;
        ctx.window->lsp_rename.new_name_input.cursor = word.size();
        ctx.window->lsp_rename.new_name_input.focused = true;
        return true;
      }
      return false;
    },
    .when = _EditorHasKeys,
  });

  reg.Register({
    .id = "editor.action.codeActions",
    .title = "Quick Fix / Code Actions",
    .category = "LSP",
    .default_shortcut = "Ctrl+.",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.window->GetEditor()) {
        ed->RequestCodeActions();
        return true;
      }
      return false;
    },
    .when = _EditorHasKeys,
  });

  // 5. AI / Claude Commands
  reg.Register({
    .id = "claude.reconnectBridge",
    .title = "Reconnect IDE Bridge",
    .category = "Claude",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->claude_bridge.Stop();
      ctx.window->app->claude_bridge.Start(GetProjectRoot(*ctx.window));
      return true;
    }
  });

  reg.Register({
    .id = "claude.sendSelection",
    .title = "Send Selection to Claude",
    .category = "Claude",
    .default_shortcut = "Ctrl+Alt+K",
    .execute = [](CommandContext &ctx) {
      ClaudeSelectionInfo sel = GetClaudeSelectionInfo(*ctx.window);
      if (sel.has_file) {
        ctx.window->app->claude_bridge.NotifyAtMentioned(sel.file, sel.start_line, sel.end_line, sel.text);
      }
      return true;
    }
  });

  reg.Register({
    .id = "llm.toggleCompletion",
    .title = "Toggle Inline Completion",
    .category = "AI",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->config.llm.enabled = !ctx.window->app->config.llm.enabled;
      if (!ctx.window->app->config.llm.enabled) {
        auto *editor = ctx.window->GetEditor();
        if (editor) editor->ClearGhostText();
      }
      return true;
    }
  });

  reg.Register({
    .id = "llm.triggerCompletion",
    .title = "Trigger Inline Completion Now",
    .category = "AI",
    .default_shortcut = "Ctrl+Space",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      if (editor) {
        editor->ghost_pending = true;
        editor->last_edit_time = 0;
      }
      return true;
    },
    .when = _EditorHasKeys,
  });

  reg.Register({
    .id = "editor.action.acceptGhostWord",
    .title = "Accept Inline Suggestion Word",
    .category = "AI",
    .default_shortcut = "Alt+Right",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      if (editor) {
        return editor->AcceptGhostTextWord();
      }
      return false;
    },
    .when = _EditorHasKeys,
  });

  // After acceptGhostWord, which gets Alt+Right while there's a suggestion.
  reg.Register({
    .id = "workbench.action.navigateBack",
    .title = "Go Back",
    .category = "Navigation",
    .default_shortcut = "Alt+Left",
    .execute = [](CommandContext &ctx) {
      ctx.window->NavigateBack();
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.navigateForward",
    .title = "Go Forward",
    .category = "Navigation",
    .default_shortcut = "Alt+Right",
    .execute = [](CommandContext &ctx) {
      ctx.window->NavigateForward();
      return true;
    }
  });

  reg.Register({
    .id = "editor.action.acceptGhostText",
    .title = "Accept Inline Suggestion",
    .category = "AI",
    .default_shortcut = "Tab",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      if (editor) {
        return editor->AcceptGhostText();
      }
      return false;
    },
    .when = _EditorHasKeys,
  });

  reg.Register({
    .id = "editor.action.aiEdit",
    .title = "Edit Code with AI Instruction",
    .category = "AI",
    .default_shortcut = "Ctrl+I",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      if (!editor) return false;

      ctx.window->ai_edit.open = true;
      ctx.window->ai_edit.show_diff_preview = false;
      ctx.window->ai_edit.is_generating = false;
      ctx.window->ai_edit.input.buf.clear();
      ctx.window->ai_edit.input.cursor = 0;
      ctx.window->ai_edit.input.focused = true;

      // Select active selection range, or whole line / whole buffer if no selection
      if (!editor->buffer.CursorsEqual(editor->cursor_a, editor->cursor_b)) {
        BufferCurs p1 = std::min(editor->cursor_a, editor->cursor_b);
        BufferCurs p2 = std::max(editor->cursor_a, editor->cursor_b);
        ctx.window->ai_edit.target_range = {p1, p2};
      } else {
        int l = editor->cursor_a.line;
        ctx.window->ai_edit.target_range = editor->buffer.GetLineRangeInside(l);
      }
      ctx.window->ai_edit.original_code = editor->buffer.GetRange(ctx.window->ai_edit.target_range);
      return true;
    },
    .when = _EditorHasKeys,
  });

  // 6. Debug / DAP Commands
  reg.Register({
    .id = "workbench.action.debug.start",
    .title = "Start / Continue Debugging",
    .category = "Debug",
    .default_shortcut = "F5",
    .execute = [](CommandContext &ctx) {
      if (ctx.window->app->dap.state == DapSessionState::PAUSED) {
        ctx.window->app->dap.Continue();
      } else if (ctx.window->app->dap.state == DapSessionState::IDLE || ctx.window->app->dap.state == DapSessionState::STOPPED) {
        auto *editor = ctx.window->GetEditor();
        if (editor && editor->file_target.is_file && !editor->file_target.filename.empty()) {
          ctx.window->app->dap.StartDebuggingForFile(editor->file_target.filename);
          ctx.window->layout.show_sidebar = true;
          ctx.window->layout.show_sidebar_panel = true;
          ctx.window->sidebar_view = SidebarViewKind::DEBUGGER;
        }
      }
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.debug.stop",
    .title = "Stop Debugging",
    .category = "Debug",
    .default_shortcut = "Shift+F5",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->dap.StopDebugging();
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.debug.restart",
    .title = "Restart Debugging",
    .category = "Debug",
    .default_shortcut = "Ctrl+Shift+F5",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      if (editor && editor->file_target.is_file && !editor->file_target.filename.empty()) {
        ctx.window->app->dap.StartDebuggingForFile(editor->file_target.filename);
      }
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.debug.stepOver",
    .title = "Step Over",
    .category = "Debug",
    .default_shortcut = "F10",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->dap.StepOver();
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.debug.stepInto",
    .title = "Step Into",
    .category = "Debug",
    .default_shortcut = "F11",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->dap.StepInto();
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.debug.stepOut",
    .title = "Step Out",
    .category = "Debug",
    .default_shortcut = "Shift+F11",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->dap.StepOut();
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.debug.pause",
    .title = "Pause Execution",
    .category = "Debug",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->dap.Pause();
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.debug.toggleBreakpoint",
    .title = "Toggle Line Breakpoint",
    .category = "Debug",
    .default_shortcut = "F9",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      if (editor && editor->file_target.is_file && !editor->file_target.filename.empty()) {
        int line = editor->cursor_a.line + 1; // 1-based
        ctx.window->app->dap.ToggleBreakpoint(editor->file_target.filename, line);
        return true;
      }
      return false;
    }
  });

  reg.Register({
    .id = "workbench.action.debug.openSidebar",
    .title = "Open Debugger Sidebar",
    .category = "Debug",
    .default_shortcut = "Ctrl+Shift+D",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::DEBUGGER;
      return true;
    }
  });

  // 12. AI Commands
  reg.Register({
    .id = "workbench.action.aiSearch",
    .title = "Semantic Code Search",
    .category = "AI",
    .default_shortcut = "Ctrl+Shift+A",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::SEARCH;
      ctx.window->search_view.kind = SearchKind::SEMANTIC;
      ctx.window->search_view.query_input.focused = true;
      ctx.window->search_view.path_input.focused = false;
      return true;
    }
  });

  reg.Register({
    .id = "ai.action.indexWorkspace",
    .title = "Reindex Workspace for AI Semantic Search",
    .category = "AI",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      std::string root = GetProjectRoot(*ctx.window);
      if (root != ".") {
        ctx.window->IndexWorkspaceForAi(root);
        return true;
      }
      return false;
    }
  });

  // 13. SQLite Database Commands
  reg.Register({
    .id = "workbench.action.openSqlite",
    .title = "SQLite: Open Database Explorer",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::SQLITE;
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.newQuery",
    .title = "SQLite: New SQL Query Editor",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->sqlite_view.OpenNewQueryTab(*ctx.window);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.executeQuery",
    .title = "SQLite: Execute SQL Query",
    .category = "Database",
    .default_shortcut = "Ctrl+Enter",
    .execute = [](CommandContext &ctx) {
      ctx.window->sqlite_view.ExecuteActiveEditorQuery(*ctx.window);
      return true;
    },
    .when = [](const CommandContext &ctx) { return ctx.window->sqlite_view.IsConnected(); }
  });

  reg.Register({
    .id = "workbench.action.sqlite.exportCsv",
    .title = "SQLite: Export Query Results as CSV",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      std::string tbl = ctx.window->sqlite_view.last_result_table;
      std::string out = "query_result_" + (tbl.empty() ? "data" : tbl) + ".csv";
      return ctx.window->sqlite_view.ExportLastResultToCsv(out);
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.exportJson",
    .title = "SQLite: Export Query Results as JSON",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      std::string tbl = ctx.window->sqlite_view.last_result_table;
      std::string out = "query_result_" + (tbl.empty() ? "data" : tbl) + ".json";
      return ctx.window->sqlite_view.ExportLastResultToJson(out);
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.history",
    .title = "SQLite: Toggle Query History",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::SQLITE;
      ctx.window->sqlite_view.history_expanded = !ctx.window->sqlite_view.history_expanded;
      return true;
    }
  });
}


// Multi-Window Commands - added as part of multi-window support implementation
void RegisterWindowCommands(RedactorApp &app)
{
  auto &reg = app.commands;

  reg.Register({
    .id = "workbench.action.newWindow",
    .title = "New Window",
    .category = "Window",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->app->CreateWindow("redactor", 1280, 720);
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.closeWindow",
    .title = "Close Window",
    .category = "Window",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (ctx.window->app->windows.size() > 1) {
        RequestCloseWindow(*ctx.window);
      }
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.moveTabToNewWindow",
    .title = "Move Tab to New Window",
    .category = "Window",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *window = ctx.window;
      DockNode *leaf = window->dock.GetActiveLeaf();
      if (!leaf || leaf->editor_index < 0) return false;
      int editor_index = leaf->editor_index;

      // Remove from source
      window->dock.CloseTab(leaf->id, leaf->active_tab_index);
      if (leaf->tabs.empty() && window->dock.LeafCount() > 1) {
        window->dock.CloseLeaf(leaf->id);
      }

      // Create new window and add tab
      int wx, wy, ww, wh;
      SDL_GetWindowPosition(window->sdl_window, &wx, &wy);
      SDL_GetWindowSize(window->sdl_window, &ww, &wh);
      RedactorWindow *new_win = window->app->CreateWindow("redactor", ww, wh);
      SDL_SetWindowPosition(new_win->sdl_window, wx + 50, wy + 50);
      
      DockNode *new_leaf = new_win->dock.GetActiveLeaf();
      if (!new_leaf) new_leaf = new_win->dock.root.get();
      if (new_leaf) {
        new_leaf->tabs.push_back(editor_index);
        new_leaf->active_tab_index = new_leaf->tabs.size() - 1;
        new_leaf->editor_index = editor_index;
      }
      return true;
    },
    .is_enabled = [](const CommandContext &ctx) {
      DockNode *leaf = ctx.window->dock.GetActiveLeaf();
      return leaf && leaf->editor_index >= 0;
    }
  });

  reg.Register({
    .id = "workbench.action.moveTabToNextWindow",
    .title = "Move Tab to Next Window",
    .category = "Window",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *window = ctx.window;
      auto &windows = window->app->windows;
      if (windows.size() < 2) return false;

      DockNode *leaf = window->dock.GetActiveLeaf();
      if (!leaf || leaf->editor_index < 0) return false;
      int editor_index = leaf->editor_index;

      // Find the next window in the list
      RedactorWindow *target = nullptr;
      for (size_t i = 0; i < windows.size(); i++) {
        if (windows[i].get() == window) {
          target = windows[(i + 1) % windows.size()].get();
          break;
        }
      }
      if (!target || target == window) return false;

      // Remove from source
      window->dock.CloseTab(leaf->id, leaf->active_tab_index);
      if (leaf->tabs.empty() && window->dock.LeafCount() > 1) {
        window->dock.CloseLeaf(leaf->id);
      }

      // Add to target
      // Note: EnsureEditorInTabs logic is inside RedactorWindow.cpp, we don't have access to it here!
      // But we can just use target->dock.AddTab(target->dock.GetActiveLeaf()->id, editor_index) 
      // Actually EnsureEditorInTabs is static in RedactorWindow.cpp. 
      // Let me just manually push the tab.
      DockNode *target_leaf = target->dock.GetActiveLeaf();
      if (!target_leaf) target_leaf = target->dock.root.get();
      if (target_leaf) {
        target_leaf->tabs.push_back(editor_index);
        target_leaf->active_tab_index = target_leaf->tabs.size() - 1;
        target_leaf->editor_index = editor_index;
      }
      return true;
    },
    .is_enabled = [](const CommandContext &ctx) {
      DockNode *leaf = ctx.window->dock.GetActiveLeaf();
      return leaf && leaf->editor_index >= 0 && ctx.window->app->windows.size() >= 2;
    }
  });
}
