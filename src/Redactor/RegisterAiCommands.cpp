#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "AgentFeature.hpp"

void RegisterAiCommands(RedactorApp &app)
{
  auto &reg = app.commands;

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
        if (editor) editor->ghost.Clear();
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
        editor->ghost.Ask();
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
    },
    // Alt+Left/Right in a find, REPL or picker field must not move the editor behind it.
    .when = [](const CommandContext &ctx) { return !ctx.window->TextFieldHasKeys(); },
  });

  reg.Register({
    .id = "workbench.action.navigateForward",
    .title = "Go Forward",
    .category = "Navigation",
    .default_shortcut = "Alt+Right",
    .execute = [](CommandContext &ctx) {
      ctx.window->NavigateForward();
      return true;
    },
    // Alt+Left/Right in a find, REPL or picker field must not move the editor behind it.
    .when = [](const CommandContext &ctx) { return !ctx.window->TextFieldHasKeys(); },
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

      ctx.window->DismissAiEdit(); // what an earlier prompt was still waiting for
      ctx.window->ai_edit.open = true;
      ctx.window->ai_edit.show_diff_preview = false;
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

}
