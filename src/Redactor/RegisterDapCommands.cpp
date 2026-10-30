#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"

void RegisterDapCommands(RedactorApp &app)
{
  auto &reg = app.commands;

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
    },
    // F9 while a find or REPL field is typing must not mark the editor behind it.
    .when = [](const CommandContext &ctx) { return !ctx.window->TextFieldHasKeys(); },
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

}
