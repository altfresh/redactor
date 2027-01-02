#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Redactor_Views.hpp"
#include "TerminalTab.hpp"

// Opens the file switcher with `prefill` in its box, or closes it if it is open.
static void ToggleFileSwitcher(RedactorWindow &window, const std::string &prefill)
{
  auto &switcher = window.file_switcher;
  switcher.open = !switcher.open;
  if (!switcher.open) return;
  window.action_menu.open = false;
  window.symbol_picker.open = false;
  switcher.selected = 0;
  switcher.execute = false;
  switcher.search.buf = prefill;
  switcher.search.cursor = prefill.size();
  switcher.search.focused = true;
  switcher.indexed_files.clear();
  if (window.file_tree.has_value()) {
    for (const auto &node : window.file_tree->nodes) {
      if (!node.is_directory) switcher.indexed_files.push_back(node.path.string());
    }
  }
}

void RegisterLayoutCommands(RedactorApp &app)
{
  auto &reg = app.commands;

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
      if (ctx.window->layout.show_term && ctx.window->terminals.empty()) ctx.window->CreateTerminal();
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
      // Next to the one being typed in: a pane's in that pane.
      if (ctx.window->PaneTerminalHasKeys() || (ctx.window->app->desktop_mode && !ctx.window->PanelTerminalHasKeys())) {
        OpenTerminalTab(*ctx.window);
      } else {
        ctx.window->FocusTerminal(ctx.window->CreateTerminal());
      }
      return true;
    },
    .in_terminal = true,
  });

  reg.Register({
    .id = "terminal.action.openInEditorArea",
    .title = "Terminal: Open in Editor Area",
    .category = "Terminal",
    .execute = [](CommandContext &ctx) {
      OpenTerminalTab(*ctx.window);
      return true;
    },
    .in_terminal = true,
  });

  reg.Register({
    .id = "terminal.action.splitPaneRight",
    .title = "Terminal: Open in New Pane Right",
    .category = "Terminal",
    .default_shortcut = "Ctrl+Alt+Enter",
    .execute = [](CommandContext &ctx) {
      OpenTerminalSplit(*ctx.window, DockSplitDirection::HORIZONTAL);
      return true;
    },
    .in_terminal = true,
  });

  reg.Register({
    .id = "terminal.action.splitPaneDown",
    .title = "Terminal: Open in New Pane Down",
    .category = "Terminal",
    .default_shortcut = "Ctrl+Shift+Alt+Enter",
    .execute = [](CommandContext &ctx) {
      OpenTerminalSplit(*ctx.window, DockSplitDirection::VERTICAL);
      return true;
    },
    .in_terminal = true,
  });

  // Out of a pane's terminal, where Ctrl+K (Focus Next Split Pane) is the
  // shell's. In a text editor these keys select words.
  for (bool next : {true, false}) {
    reg.Register({
      .id = next ? "terminal.action.focusNextPane" : "terminal.action.focusPreviousPane",
      .title = next ? "Terminal: Focus Next Pane" : "Terminal: Focus Previous Pane",
      .category = "Terminal",
      .default_shortcut = next ? "Ctrl+Shift+Right" : "Ctrl+Shift+Left",
      .execute = [next](CommandContext &ctx) {
        return ctx.window->app->commands.Execute(
          next ? "workbench.action.focusNextSplit" : "workbench.action.focusPrevSplit", ctx);
      },
      .when = [](const CommandContext &ctx) {
        return ctx.window->PaneTerminalHasKeys() && ctx.window->dock.LeafCount() > 1;
      },
      .in_terminal = true,
    });
  }

  reg.Register({
    .id = "workbench.action.closeTerminal",
    .title = "Close Active Terminal Tab",
    .category = "Terminal",
    .default_shortcut = "Ctrl+Shift+W",
    .execute = [](CommandContext &ctx) {
      if (ctx.window->PaneTerminalHasKeys()) {
        DockNode *leaf = ctx.window->dock.GetActiveLeaf();
        CloseTab(*ctx.window, leaf->id, leaf->active_tab_index);
      } else {
        ctx.window->CloseTerminal(ctx.window->active_terminal_idx);
      }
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
      if (ctx.window->PaneTerminalHasKeys()) {
        OpenTerminalSplit(*ctx.window, DockSplitDirection::HORIZONTAL);
      } else {
        ctx.window->ToggleSplitTerminal();
      }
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
      ToggleFileSwitcher(*ctx.window, "");
      return true;
    }
  });

  // The switcher in line mode: ":42" or ":42:5" goes to that line (and column).
  reg.Register({
    .id = "workbench.action.gotoLine",
    .title = "Go to Line...",
    .category = "Navigation",
    .default_shortcut = "Ctrl+G",
    .execute = [](CommandContext &ctx) {
      ToggleFileSwitcher(*ctx.window, ":");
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
      auto *editor = ctx.Editor();
      return editor && !editor->IsTableShown();
    }
  });

  reg.Register({
    .id = "workbench.action.openMenu",
    .title = "Open Application Menu",
    .category = "View",
    .execute = [](CommandContext &ctx) {
      if (!ctx.window || ctx.window->app->desktop_mode) return false;  // it has no menu bar
      RefreshMenuBar(*ctx.window);
      ctx.window->menu_bar.OpenMenu(0, true);
      return true;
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

  // Shell integration (OSC 133 prompt marks; fish, and zsh or bash with
  // their integration scripts, send them).
  reg.Register({
    .id = "terminal.action.previousPrompt",
    .title = "Terminal: Go to Previous Prompt",
    .category = "Terminal",
    .default_shortcut = "Ctrl+Shift+Up",
    .execute = [](CommandContext &ctx) {
      return ctx.window->FocusedTerminal() && ctx.window->FocusedTerminal()->JumpToPrompt(-1);
    },
    .when = [](const CommandContext &ctx) { return ctx.window->TerminalHasKeys(); },
    .in_terminal = true,
  });

  reg.Register({
    .id = "terminal.action.nextPrompt",
    .title = "Terminal: Go to Next Prompt",
    .category = "Terminal",
    .default_shortcut = "Ctrl+Shift+Down",
    .execute = [](CommandContext &ctx) {
      return ctx.window->FocusedTerminal() && ctx.window->FocusedTerminal()->JumpToPrompt(1);
    },
    .when = [](const CommandContext &ctx) { return ctx.window->TerminalHasKeys(); },
    .in_terminal = true,
  });

  reg.Register({
    .id = "terminal.action.selectCommandOutput",
    .title = "Terminal: Select Command Output",
    .category = "Terminal",
    .default_shortcut = "Ctrl+Shift+Alt+Up",
    .execute = [](CommandContext &ctx) {
      return ctx.window->FocusedTerminal() && ctx.window->FocusedTerminal()->SelectCommandOutput();
    },
    .when = [](const CommandContext &ctx) { return ctx.window->TerminalHasKeys(); },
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
    .id = "editor.action.toggleStickyScroll",
    .title = "Toggle Sticky Scroll",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (auto *editor = ctx.Editor()) editor->sticky_scroll = !editor->sticky_scroll;
      return true;
    }
  });

  reg.Register({
    .id = "editor.action.toggleBreadcrumbs",
    .title = "Toggle Breadcrumbs",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (auto *editor = ctx.Editor()) editor->show_breadcrumbs = !editor->show_breadcrumbs;
      return true;
    }
  });

  reg.Register({
    .id = "editor.action.toggleWhitespace",
    .title = "Toggle Show Whitespace",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (auto *editor = ctx.Editor()) editor->show_whitespace = !editor->show_whitespace;
      return true;
    }
  });

  reg.Register({
    .id = "editor.action.toggleIndentGuides",
    .title = "Toggle Indent Guides",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (auto *editor = ctx.Editor()) editor->show_indent_guides = !editor->show_indent_guides;
      return true;
    }
  });

  // A file tab as a hexdump and back, in place (#468).
  reg.Register({
    .id = "view.reopenAsHex",
    .title = "Reopen Editor as Hex",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      Editor *editor = ctx.Editor();
      return editor && editor->ReopenAsHex();
    },
    .is_enabled = [](const CommandContext &ctx) {
      Editor *editor = ctx.Editor();
      return editor && editor->file_target.is_file && !editor->IsHex() && !editor->is_dirty && !editor->IsSpecialTab();
    }
  });

  reg.Register({
    .id = "view.reopenAsText",
    .title = "Reopen Editor as Text",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      Editor *editor = ctx.Editor();
      return editor && editor->ReopenAsText();
    },
    .is_enabled = [](const CommandContext &ctx) {
      Editor *editor = ctx.Editor();
      return editor && editor->IsHex() && editor->Hex()->head_is_text;
    }
  });

  reg.Register({
    .id = "editor.action.toggleSpellcheck",
    .title = "Toggle Spellcheck",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (auto *editor = ctx.Editor()) editor->spellcheck = !editor->spellcheck;
      return true;
    }
  });

  reg.Register({
    .id = "editor.action.toggleWordWrap",
    .title = "Toggle Word Wrap",
    .category = "View",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (auto *editor = ctx.Editor()) {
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
      RedactorWindow &window = *ctx.window;
      DockNode *leaf = window.dock.GetActiveLeaf();
      if (!leaf || window.dock.LeafCount() <= 1) return false;
      // Files stay open without the pane; a shell would run on unseen.
      for (size_t i = leaf->tabs.size(); i-- > 0;) {
        if (!TerminalViewOf(window.app->editor_controller.GetEditorAt(leaf->tabs[i]))) continue;
        ForceCloseTabInstance(window, leaf->id, i);
        if (leaf->tabs.empty()) return true;  // and the pane goes with its last tab
      }
      return window.dock.CloseLeaf(leaf->id);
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
          ctx.window->FocusPane();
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
          ctx.window->FocusPane();
          return true;
        }
      }
      return false;
    }
  });

}
