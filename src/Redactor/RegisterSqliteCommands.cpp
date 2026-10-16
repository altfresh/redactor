#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"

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
