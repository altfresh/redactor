#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Redactor_Views.hpp"
#include "Ext/SqliteHostApi.hpp"
#include <filesystem>

// Where an export of the last result goes: the window's open folder, else
// beside the database. Not the working directory, which is wherever the app
// happened to be started from.
static std::string _SqliteExportPath(RedactorWindow &window, const std::string &extension)
{
  const SqliteView &sqlite = window.sqlite_view;
  std::filesystem::path dir = window.file_tree.has_value() && window.file_tree->GetRoot()
    ? std::filesystem::path(GetProjectRoot(window))
    : std::filesystem::path(sqlite.path_input.buf).parent_path();
  std::string table = sqlite.last_result_table.empty() ? "data" : sqlite.last_result_table;
  return (dir / ("query_result_" + table + extension)).string();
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
      if (SelectSqlitePanel(*ctx.window)) {
        return true;
      }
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
      ExtHost::CallScope scope(ctx.window->app->ext_host, ctx.window);
      if (SqliteHostApi::HasOpenConnections() && ctx.window->app->ext_host.ExecuteCommand("sqlite.runQuery")) {
        return true;
      }
      if (ctx.window->sqlite_view.IsConnected()) {
        ctx.window->sqlite_view.ExecuteActiveEditorQuery(*ctx.window);
        return true;
      }
      if (ctx.window->app->ext_host.ExecuteCommand("sqlite.runQuery")) {
        return true;
      }
      ctx.window->sqlite_view.ExecuteActiveEditorQuery(*ctx.window);
      return true;
    },
    .when = [](const CommandContext &ctx) {
      return ctx.window->app->ext_host.IsPluginEnabled("sqlite") || ctx.window->sqlite_view.IsConnected();
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.exportCsv",
    .title = "SQLite: Export Query Results as CSV",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      return ctx.window->sqlite_view.ExportLastResultToCsv(_SqliteExportPath(*ctx.window, ".csv"));
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.exportJson",
    .title = "SQLite: Export Query Results as JSON",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      return ctx.window->sqlite_view.ExportLastResultToJson(_SqliteExportPath(*ctx.window, ".json"));
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.history",
    .title = "SQLite: Toggle Query History",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->sqlite_view.history_expanded = !ctx.window->sqlite_view.history_expanded;
      if (SelectSqlitePanel(*ctx.window)) {
        auto runner = UmkaHostApi::GetUmkaRunner("sqlite");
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
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::SQLITE;
      return true;
    }
  });
}
