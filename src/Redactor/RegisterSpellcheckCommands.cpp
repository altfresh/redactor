#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"

// Spellcheck's commands on the active editor (the toggle is with the other
// view toggles, in RegisterLayoutCommands).
void RegisterSpellcheckCommands(RedactorApp &app)
{
  auto &reg = app.commands;

  reg.Register({
    .id = "editor.action.spellcheck.addToDictionary",
    .title = "Spellcheck: Add Word to Dictionary",
    .category = "Editor",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      Editor *editor = ctx.window->GetEditor();
      if (!editor) return false;
      std::optional<SpellMark> mark = editor->MisspellingAt(editor->cursor_a);
      if (!mark) return false;
      std::string word(editor->buffer.GetLineText(mark->line, mark->col_start, mark->col_end));
      // Every editor's marks were found with the old words: they recheck.
      return ctx.window->app->spellchecker.AddToUserDictionary(word);
    }
  });

  for (bool forward : {true, false}) {
    reg.Register({
      .id = forward ? "editor.action.spellcheck.next" : "editor.action.spellcheck.previous",
      .title = forward ? "Spellcheck: Next Misspelling" : "Spellcheck: Previous Misspelling",
      .category = "Editor",
      .default_shortcut = "",
      .execute = [forward](CommandContext &ctx) {
        Editor *editor = ctx.window->GetEditor();
        return editor && editor->NextMisspelling(forward);
      }
    });
  }

  // Corrections in the quick-fix menu, with no language server: each replaces
  // the word; the last entry runs addToDictionary instead (ApplyCodeAction
  // runs the app's own commands here).
  reg.Register({
    .id = "editor.action.spellcheck.suggest",
    .title = "Spellcheck: Suggest Corrections",
    .category = "Editor",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      Editor *editor = ctx.window->GetEditor();
      if (!editor) return false;
      std::optional<SpellMark> mark = editor->MisspellingAt(editor->cursor_a);
      if (!mark) return false;
      std::string word(editor->buffer.GetLineText(mark->line, mark->col_start, mark->col_end));

      std::vector<LspCodeAction> actions;
      for (std::string &fix : ctx.window->app->spellchecker.Suggest(word)) {
        LspCodeAction action;
        action.title = fix;
        action.kind = "quickfix";
        action.edit = LspWorkspaceEdit{
          .changes = {{editor->file_target.filename, {LspTextEdit{mark->line, mark->col_start, mark->line, mark->col_end, std::move(fix)}}}},
          .available = true,
        };
        actions.push_back(std::move(action));
      }
      LspCodeAction add;
      add.title = "Add \"" + word + "\" to dictionary";
      add.kind = "quickfix";
      add.command = LspCommand{.title = add.title, .command = "editor.action.spellcheck.addToDictionary", .arguments = ""};
      actions.push_back(std::move(add));

      auto &menu = ctx.window->lsp_code_actions;
      menu.actions = std::move(actions);
      menu.selected = 0;
      menu.open = true;
      return true;
    }
  });
}
