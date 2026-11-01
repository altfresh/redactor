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

  auto line_command = [&reg](const char *id, const char *title, const char *shortcut,
                             std::function<void(Editor &)> run,
                             std::function<bool(const CommandContext &)> when = _EditorHasKeys) {
    reg.Register({
      .id = id,
      .title = title,
      .category = "Editor",
      .default_shortcut = shortcut,
      .execute = [run](CommandContext &ctx) {
        Editor *ed = ctx.window->GetEditor();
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
  // For the Edit menu: the editor handles these keys itself, so no shortcut.
  line_command("editor.action.cut", "Cut", "", [](Editor &ed) { if (!ed.read_only) ed.Cut(); });
  line_command("editor.action.copy", "Copy", "", [](Editor &ed) { ed.Copy(); });
  line_command("editor.action.paste", "Paste", "", [](Editor &ed) { if (!ed.read_only) ed.Paste(); });
  line_command("editor.action.selectAll", "Select All", "", [](Editor &ed) { ed.SelectAll(); });
  line_command("editor.action.selectLine", "Select Line", "", [](Editor &ed) { ed.SelectLine(); });
  // Ctrl+Enter is also the SQLite query editor's "run": there it stays that.
  auto not_sql = [](const CommandContext &ctx) {
    return _EditorHasKeys(ctx) && !ctx.window->GetEditor()->is_sql_scratch;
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

}
