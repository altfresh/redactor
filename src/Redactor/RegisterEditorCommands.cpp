#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"

void RegisterEditorCommands(RedactorApp &app)
{
  auto &reg = app.commands;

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
      Editor *ed = ctx.Editor();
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
      Editor *ed = ctx.Editor();
      if (!ed) return false;
      ed->Redo();
      return true;
    },
    .when = _EditorHasKeys,
  });

  auto line_command = [&reg](const char *id, const char *title, const char *shortcut,
                             std::function<void(Editor &)> run,
                             std::function<bool(const CommandContext &)> when = _EditorHasKeys) {
    reg.Register({
      .id = id,
      .title = title,
      .category = "Editor",
      .default_shortcut = shortcut,
      .execute = [run](CommandContext &ctx) {
        Editor *ed = ctx.Editor();
        if (!ed) return false;
        run(*ed);
        return true;
      },
      .when = when,
    });
  };
  line_command("editor.action.duplicateLinesDown", "Duplicate Line Down", "Shift+Alt+Down",
               [](Editor &ed) { ed.DuplicateLines(true); });
  line_command("editor.action.duplicateLinesUp", "Duplicate Line Up", "Shift+Alt+Up",
               [](Editor &ed) { ed.DuplicateLines(false); });
  line_command("editor.action.deleteLines", "Delete Line", "Ctrl+Shift+K",
               [](Editor &ed) { ed.DeleteLines(); });
  // Ctrl+J, as in Sublime (and VS Code on macOS); Ctrl+K Ctrl+J stays unfold all.
  line_command("editor.action.joinLines", "Join Lines", "Ctrl+J", [](Editor &ed) { ed.JoinLines(); });
  line_command("editor.action.indentLines", "Indent Line", "Ctrl+]", [](Editor &ed) { ed.IndentLines(); });
  line_command("editor.action.outdentLines", "Outdent Line", "Ctrl+[", [](Editor &ed) { ed.OutdentLines(); });
  line_command("editor.action.jumpToBracket", "Go to Matching Bracket", "Ctrl+Shift+\\", [](Editor &ed) { ed.GoToMatchingBracket(); });
  line_command("editor.action.fold", "Fold", "Ctrl+Shift+[", [](Editor &ed) { ed.FoldAtCursor(); });
  line_command("editor.action.unfold", "Unfold", "Ctrl+Shift+]", [](Editor &ed) { ed.UnfoldAtCursor(); });
  line_command("editor.action.foldAll", "Fold All", "Ctrl+K Ctrl+0", [](Editor &ed) { ed.FoldAll(); });
  line_command("editor.action.unfoldAll", "Unfold All", "Ctrl+K Ctrl+J", [](Editor &ed) { ed.UnfoldAll(); });
  // Bookmarks. F2 is Rename, so next/previous take Visual Studio's chords.
  line_command("editor.action.toggleBookmark", "Toggle Bookmark", "Ctrl+F2",
               [](Editor &ed) { ed.ToggleBookmark(ed.cursor_a.line); });
  line_command("editor.action.nextBookmark", "Next Bookmark", "Ctrl+K Ctrl+N",
               [](Editor &ed) { ed.JumpToBookmark(true); });
  line_command("editor.action.previousBookmark", "Previous Bookmark", "Ctrl+K Ctrl+P",
               [](Editor &ed) { ed.JumpToBookmark(false); });
  line_command("editor.action.clearBookmarks", "Clear Bookmarks", "", [](Editor &ed) { ed.ClearBookmarks(); });
  reg.Register({
    .id = "editor.action.goToBookmark",
    .title = "Go to Bookmark...",
    .category = "Editor",
    .execute = [](CommandContext &ctx) {
      // Every open file's bookmarks, as "file:line" and the line's text.
      struct Target { std::string path; I32 line; };
      std::vector<Target> targets;
      std::vector<RedactorWindow::PluginQuickPickItem> items;
      std::filesystem::path root = GetProjectRoot(*ctx.window);
      for (const auto &ed : ctx.window->app->editor_controller.editors) {
        if (!ed || !ed->file_target.is_file || ed->IsSpecialTab()) continue;
        std::string rel = std::filesystem::path(ed->file_target.filename).lexically_relative(root).generic_string();
        if (rel.empty() || rel.starts_with("..")) rel = ed->file_target.filename;
        for (I32 line : ed->bookmarks) {
          const std::string &text = ed->buffer.lines[line].data;
          size_t indent = text.find_first_not_of(" \t");
          items.push_back({std::to_string(targets.size()), rel + ":" + std::to_string(line + 1),
                           indent == std::string::npos ? "" : text.substr(indent)});
          targets.push_back({ed->file_target.filename, line});
        }
      }
      if (items.empty()) return false;

      RedactorWindow *w = ctx.window;
      auto &pick = w->plugin_quick_pick;
      if (pick.open && pick.on_select) pick.on_select(nullptr);
      pick.open = true;
      pick.selected = 0;
      pick.item_count = (IZ)items.size();
      pick.execute = false;
      pick.hovered = false;
      pick.search.buf.clear();
      pick.search.cursor = 0;
      pick.search.sel_start = (size_t)-1;
      pick.search.focused = true;
      pick.placeholder = "Go to bookmark";
      pick.items = std::move(items);
      pick.on_select = [w, targets](const RedactorWindow::PluginQuickPickItem *item) {
        if (!item) return;
        const Target &target = targets[std::stoul(item->id)];
        w->PushNavLocation();
        TryOpenFile(*w, target.path);
        Editor *ed = w->GetEditor();
        if (!ed || ed->file_target.filename != target.path) return;
        ed->cursor_a = ed->cursor_b = {Math::Min(target.line, (I32)ed->buffer.lines.size() - 1), 0};
        ed->CenterScrollToCursor();
      };
      return true;
    },
  });
  // For the Edit menu: the editor handles these keys itself, so no shortcut.
  line_command("editor.action.cut", "Cut", "", [](Editor &ed) { if (!ed.read_only) ed.Cut(); });
  line_command("editor.action.copy", "Copy", "", [](Editor &ed) { ed.Copy(); });
  line_command("editor.action.paste", "Paste", "", [](Editor &ed) { if (!ed.read_only) ed.Paste(); });
  line_command("editor.action.selectAll", "Select All", "", [](Editor &ed) { ed.SelectAll(); });
  line_command("editor.action.selectLine", "Select Line", "", [](Editor &ed) { ed.SelectLine(); });
  // Ctrl+Enter is also the SQLite query editor's "run": there it stays that.
  auto not_sql = [](const CommandContext &ctx) {
    return _EditorHasKeys(ctx) && !ctx.Editor()->is_sql_scratch;
  };
  line_command("editor.action.insertLineBelow", "Insert Line Below", "Ctrl+Enter",
               [](Editor &ed) { ed.InsertLine(true); }, not_sql);
  line_command("editor.action.insertLineAbove", "Insert Line Above", "Ctrl+Shift+Enter",
               [](Editor &ed) { ed.InsertLine(false); }, not_sql);

  reg.Register({
    .id = "editor.action.format",
    .title = "Format Document",
    .category = "LSP",
    .default_shortcut = "Shift+Alt+F",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.Editor()) {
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
      if (auto *ed = ctx.Editor()) {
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
      if (auto *ed = ctx.Editor()) {
        ed->RequestSignatureHelp();
        return true;
      }
      return false;
    },
    .when = _EditorHasKeys,
  });

  reg.Register({
    .id = "workbench.actions.view.problems",
    .title = "Go to Problem in Open Files...",
    .category = "LSP",
    .default_shortcut = "Ctrl+Shift+M",
    .execute = [](CommandContext &ctx) {
      if (!ctx.window) return false;
      ctx.window->OpenDiagnosticsPicker();
      return true;
    },
  });

  reg.Register({
    .id = "editor.action.marker.next",
    .title = "Go to Next Problem (Error, Warning)",
    .category = "LSP",
    .default_shortcut = "F8",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.Editor()) return ed->JumpToDiagnostic(true);
      return false;
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *ed = ctx.Editor();
      return ed && ed->HasDiagnostics();
    },
    .when = _EditorHasKeys,
  });
  reg.Register({
    .id = "editor.action.marker.prev",
    .title = "Go to Previous Problem (Error, Warning)",
    .category = "LSP",
    .default_shortcut = "Shift+F8",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.Editor()) return ed->JumpToDiagnostic(false);
      return false;
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *ed = ctx.Editor();
      return ed && ed->HasDiagnostics();
    },
    .when = _EditorHasKeys,
  });

  reg.Register({
    .id = "editor.action.goToDefinition",
    .title = "Go to Definition",
    .category = "LSP",
    .default_shortcut = "F12",
    .execute = [](CommandContext &ctx) {
      if (auto *ed = ctx.Editor()) {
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
      if (auto *ed = ctx.Editor()) {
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
      if (auto *ed = ctx.Editor()) {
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
      if (auto *ed = ctx.Editor()) {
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
      if (auto *ed = ctx.Editor()) {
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
      if (auto *ed = ctx.Editor()) {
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
      if (auto *ed = ctx.Editor()) {
        ed->RequestCodeActions();
        return true;
      }
      return false;
    },
    .when = _EditorHasKeys,
  });

}
