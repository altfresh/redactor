#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Redactor_Views.hpp"
#include "Ext/SqliteHostApi.hpp"
#include "Doctor/Doctor.hpp"
#include <fstream>

// The last query's result as CSV: the one the extension stored, or else the
// text of the table shown (the active editor's, or any open one's).
static std::string _ResultCsv(CommandContext &ctx)
{
  std::string csv = SqliteHostApi::GetLastResultCsv();
  if (!csv.empty()) return csv;
  Editor *ed = ctx.Editor();
  if (!ed || !ed->CanShowTable()) {
    ed = nullptr;
    for (auto &e : ctx.window->app->editor_controller.editors) {
      if (e->CanShowTable()) { ed = e.get(); break; }
    }
  }
  return ed ? ed->buffer.GetRange(ed->buffer.GetWholeRange()) : "";
}

// Asks where to save `text` (never overwriting a file unasked), then writes it.
static bool _ExportResult(CommandContext &ctx, std::string text, const char *suggested_name)
{
  if (text.empty()) return false;
  ctx.window->app->pick_save_path(*ctx.window, suggested_name, [text = std::move(text)](std::string path) {
    if (path.empty()) return;
    std::ofstream file(path, std::ios::binary);
    if (!file || !(file << text)) Doctor::LogError("Can't write %s", path.c_str());
  });
  return true;
}

void RegisterSqliteCommands(RedactorApp &app)
{
  auto &reg = app.commands;

  // 13. SQLite Database Commands
  reg.Register({
    .id = "workbench.action.openSqlite",
    .title = "SQLite: Open Database Explorer",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      return SelectSqlitePanel(*ctx.window);
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.newQuery",
    .title = "SQLite: New SQL Query Editor",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ExtHost::CallScope scope(ctx.window->app->ext_host, ctx.window);
      if (ctx.window->app->ext_host.ExecuteCommand("sqlite.newQuery")) {
        if (!ctx.window->app->editor_controller.editors.empty()) {
          auto *ed = ctx.window->app->editor_controller.editors.back().get();
          if (ed) {
            ed->is_sql_scratch = true;
            ed->file_target.filename = "query.sql";
            ed->file_target.is_file = true;
          }
        }
        return true;
      }
      return false;
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.executeQuery",
    .title = "SQLite: Execute SQL Query",
    .category = "Database",
    .default_shortcut = "Ctrl+Enter",
    .execute = [](CommandContext &ctx) {
      ExtHost::CallScope scope(ctx.window->app->ext_host, ctx.window);
      return ctx.window->app->ext_host.ExecuteCommand("sqlite.runQuery");
    },
    // Ctrl+Enter in a REPL, agent or picker field must not run the query in the editor behind it.
    .when = [](const CommandContext &ctx) {
      return ctx.window->app->ext_host.IsPluginEnabled("sqlite") && !ctx.window->TextFieldHasKeys();
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.exportCsv",
    .title = "SQLite: Export Query Results as CSV",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      return _ExportResult(ctx, _ResultCsv(ctx), "query_result.csv");
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.exportJson",
    .title = "SQLite: Export Query Results as JSON",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      std::string json = SqliteHostApi::GetLastResultJson();
      if (json.empty()) json = SqliteHostApi::CsvToJson(_ResultCsv(ctx));
      return _ExportResult(ctx, std::move(json), "query_result.json");
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.history",
    .title = "SQLite: Toggle Query History",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (SelectSqlitePanel(*ctx.window)) {
        auto runner = ScriptHost::GetUmkaRunner("sqlite");
        if (runner && runner->IsAlive() && ctx.window->app) {
          ctx.window->app->ext_host.CallUmkaOnWindow(ctx.window, runner, [&]() {
            if (runner->HasEntry("onPanelEvent")) {
              runner->CallEntryWithStrArgs("onPanelEvent", {"explorer", "tog_hist"});
            }
          });
          ExtHost::MarkPanelsStale(ctx.window->app->ext_host.panels, "sqlite");
          return true;
        }
      }
      return false;
    }
  });
}
