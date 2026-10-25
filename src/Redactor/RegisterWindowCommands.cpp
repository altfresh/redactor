#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"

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
