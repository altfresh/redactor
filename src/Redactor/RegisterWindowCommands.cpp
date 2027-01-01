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
      // (A desktop window has no close button: this is its way out.)
      if (ctx.window->app->windows.size() > 1 || ctx.window->app->desktop_mode) {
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
      int wx = 0, wy = 0;
      SDL_GetWindowPosition(window->sdl_window, &wx, &wy);
      return MoveTabToNewWindow(*window, leaf->id, leaf->active_tab_index, wx + 50, wy + 50) != nullptr;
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

      // Find the next window in the list
      RedactorWindow *target = nullptr;
      for (size_t i = 0; i < windows.size(); i++) {
        if (windows[i].get() == window) {
          target = windows[(i + 1) % windows.size()].get();
          break;
        }
      }
      if (!target || target == window) return false;

      return MoveTabToWindow(*window, leaf->id, leaf->active_tab_index, *target);
    },
    .is_enabled = [](const CommandContext &ctx) {
      DockNode *leaf = ctx.window->dock.GetActiveLeaf();
      return leaf && leaf->editor_index >= 0 && ctx.window->app->windows.size() >= 2;
    }
  });
}
