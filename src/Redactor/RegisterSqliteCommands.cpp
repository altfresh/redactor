#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Redactor_Views.hpp"
#include "Ext/SqliteHostApi.hpp"
#include <filesystem>
#include <fstream>
#include <sstream>

// Where an export of the last result goes: the window's open folder, else current folder.
static std::string _SqliteExportPath(RedactorWindow &window, const std::string &extension)
{
  std::filesystem::path dir = window.file_tree.has_value() && window.file_tree->GetRoot()
    ? std::filesystem::path(GetProjectRoot(window))
    : std::filesystem::path(".");
  return (dir / ("query_result_data" + extension)).string();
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
      std::string csv = SqliteHostApi::GetLastResultCsv();
      if (csv.empty()) {
        Editor *ed = ctx.window->GetEditor();
        if (!ed || !ed->CanShowTable()) {
          for (auto &e : ctx.window->app->editor_controller.editors) {
            if (e->CanShowTable()) { ed = e.get(); break; }
          }
        }
        if (ed && ed->CanShowTable()) {
          csv = ed->buffer.GetRange(ed->buffer.GetWholeRange());
        }
      }
      if (csv.empty()) return false;
      std::string path = _SqliteExportPath(*ctx.window, ".csv");
      std::ofstream file(path);
      if (!file.is_open()) return false;
      file << csv;
      file.close();
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.exportJson",
    .title = "SQLite: Export Query Results as JSON",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      std::string json = SqliteHostApi::GetLastResultJson();
      if (json.empty()) {
        std::string csv = SqliteHostApi::GetLastResultCsv();
        if (csv.empty()) {
          Editor *ed = ctx.window->GetEditor();
          if (!ed || !ed->CanShowTable()) {
            for (auto &e : ctx.window->app->editor_controller.editors) {
              if (e->CanShowTable()) { ed = e.get(); break; }
            }
          }
          if (ed && ed->CanShowTable()) {
            csv = ed->buffer.GetRange(ed->buffer.GetWholeRange());
          }
        }
        if (!csv.empty()) {
          std::stringstream ss(csv);
          std::string line;
          std::vector<std::string> headers;
          if (std::getline(ss, line)) {
            std::stringstream hss(line);
            std::string h;
            while (std::getline(hss, h, ',')) {
              if (!h.empty() && h.front() == '"' && h.back() == '"') h = h.substr(1, h.size() - 2);
              headers.push_back(h);
            }
            json = "[\n";
            bool first_row = true;
            while (std::getline(ss, line)) {
              if (line.empty()) continue;
              if (!first_row) json += ",\n";
              first_row = false;
              json += "  {";
              std::stringstream rss(line);
              std::string val;
              size_t c = 0;
              bool first_col = true;
              while (std::getline(rss, val, ',') && c < headers.size()) {
                if (!val.empty() && val.front() == '"' && val.back() == '"') val = val.substr(1, val.size() - 2);
                if (!first_col) json += ", ";
                first_col = false;
                json += "\"" + headers[c] + "\": \"" + val + "\"";
                c++;
              }
              json += "}";
            }
            json += "\n]\n";
          }
        }
      }
      if (json.empty()) return false;
      std::string path = _SqliteExportPath(*ctx.window, ".json");
      std::ofstream file(path);
      if (!file.is_open()) return false;
      file << json;
      file.close();
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.history",
    .title = "SQLite: Toggle Query History",
    .category = "Database",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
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
      return false;
    }
  });
}
