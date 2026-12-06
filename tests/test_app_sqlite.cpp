// The SQLite explorer on a real window (test_app.hpp), against a small
// database made here, testing extension integration.
#include "test_app.hpp"
#include "Ext/SqliteHostApi.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Redactor/Redactor_Views.hpp"

#include <sqlite3.h>

namespace {

// A database with a table, an index and a view, at `path`.
void _MakeDatabase(const std::filesystem::path &path)
{
  sqlite3 *db = nullptr;
  assert(sqlite3_open(path.string().c_str(), &db) == SQLITE_OK);
  const char *sql =
    "CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT NOT NULL, count INTEGER DEFAULT 0);"
    "CREATE INDEX items_by_name ON items(name);"
    "INSERT INTO items (name, count) VALUES ('alpha', 1), ('beta', 2), ('gamma', 3);"
    "CREATE VIEW big_items AS SELECT * FROM items WHERE count > 1;";
  char *error = nullptr;
  assert(sqlite3_exec(db, sql, nullptr, nullptr, &error) == SQLITE_OK);
  sqlite3_close(db);
}

} // namespace

void test_app_sqlite_explore_query_and_export()
{
  TestApp::UserConfig("extensions_enabled = [\"sqlite\"]");
  TestApp t;
  std::filesystem::path db_path = t.workspace / "data.db";
  _MakeDatabase(db_path);

  assert(t.Command("workbench.action.openSqlite"));
  assert(OpenSqliteDatabase(t.Window(), db_path.string()));
  assert(SqliteHostApi::HasOpenConnections());

  std::vector<std::string> names = SqliteHostApi::GetAllOpenTables();
  assert(std::find(names.begin(), names.end(), "items") != names.end());
  assert(std::find(names.begin(), names.end(), "big_items") != names.end());
  assert(t.Frames(3) == SDL_APP_CONTINUE);

  // A query tab, run with the command a user would run.
  Editor *ed = t.Window().GetEditor();
  assert(ed != nullptr);
  ed->buffer.Remove(ed->buffer.GetWholeRange());
  ed->buffer.Insert({0, 0}, "SELECT name, count FROM items ORDER BY id;");
  t.Frames(2);
  assert(t.Command("workbench.action.sqlite.executeQuery"));
  t.Frames(3);

  std::string last_csv = SqliteHostApi::GetLastResultCsv();
  assert(!last_csv.empty());
  assert(last_csv.find("beta") != std::string::npos);

  // Export asks where to save (suggesting a name), writes there, and
  // never touches a file it wasn't told to; cancelled, it writes nothing.
  std::vector<std::string> suggested;
  std::string answer;
  t.app->pick_save_path = [&](RedactorWindow &, std::string name, std::function<void(std::string)> done) {
    suggested.push_back(name);
    done(answer);
  };
  std::filesystem::path csv_out = t.workspace / "out.csv", json_out = t.workspace / "out.json";
  answer = "";
  assert(t.Command("workbench.action.sqlite.exportCsv"));
  assert(!std::filesystem::exists(csv_out));
  answer = csv_out.string();
  assert(t.Command("workbench.action.sqlite.exportCsv"));
  answer = json_out.string();
  assert(t.Command("workbench.action.sqlite.exportJson"));
  assert((suggested == std::vector<std::string>{"query_result.csv", "query_result.csv", "query_result.json"}));
  assert(TestApp::ReadFile(csv_out) == last_csv);
  std::string json = TestApp::ReadFile(json_out);
  assert(json.find("\"name\": \"beta\"") != std::string::npos);
  for (const auto &entry : std::filesystem::directory_iterator(t.workspace)) {
    assert(entry.path().filename().string().rfind("query_result", 0) != 0);
  }

  // Test history toggle
  assert(t.Command("workbench.action.sqlite.history"));
  t.Frames(2);

  // Per-table actions via extension runner
  auto runner = ScriptHost::GetUmkaRunner("sqlite");
  if (runner && runner->IsAlive()) {
    t.app->ext_host.CallUmkaOnWindow(&t.Window(), runner, [&]() {
      if (runner->HasEntry("onPanelEvent")) {
        runner->CallEntryWithStrArgs("onPanelEvent", {"explorer", "cnt:items"});
        runner->CallEntryWithStrArgs("onPanelEvent", {"explorer", "ddl:items"});
      }
    });
  }
  t.Frames(2);

  // Disconnect
  if (runner && runner->IsAlive()) {
    t.app->ext_host.CallUmkaOnWindow(&t.Window(), runner, [&]() {
      if (runner->HasEntry("disconnectCurrent")) {
        runner->CallEntry("disconnectCurrent");
      }
    });
  }
  assert(!SqliteHostApi::HasOpenConnections());
  assert(t.Frames(2) == SDL_APP_CONTINUE);
}
REGISTER_TEST(test_app_sqlite_explore_query_and_export);

void test_app_sqlite_file_association()
{
  TestApp::UserConfig("extensions_enabled = [\"sqlite\"]");
  TestApp t;
  std::filesystem::path db_path = t.workspace / "records.db";
  _MakeDatabase(db_path);

  // Opening the .db file via OpenFile (simulates file tree click, drag-drop, or Ctrl+P)
  OpenFile(t.Window(), db_path.string());
  t.Frames(3);

  // Should have automatically switched sidebar to plugin panel and connected
  assert(t.Window().layout.show_sidebar);
  assert(t.Window().layout.show_sidebar_panel);
  assert(t.Window().sidebar_view == SidebarViewKind::PLUGIN_PANEL && t.Window().plugin_panel == "sqlite/explorer");
  assert(SqliteHostApi::HasOpenConnections());

  // Should have opened a query scratch tab
  Editor *ed = t.Window().GetEditor();
  assert(ed != nullptr);
  assert(ed->is_sql_scratch);

  // Test opening a file with magic header but non-standard extension (.custom_db)
  std::filesystem::path custom_path = t.workspace / "test.custom_db";
  _MakeDatabase(custom_path);
  OpenFile(t.Window(), custom_path.string());
  t.Frames(3);

  assert(SqliteHostApi::HasOpenConnections());

  auto runner = ScriptHost::GetUmkaRunner("sqlite");
  if (runner && runner->IsAlive()) {
    t.app->ext_host.CallUmkaOnWindow(&t.Window(), runner, [&]() {
      if (runner->HasEntry("disconnectCurrent")) {
        runner->CallEntry("disconnectCurrent");
      }
    });
  }
}
REGISTER_TEST(test_app_sqlite_file_association);

void test_app_sqlite_standalone_mode()
{
  // 1. TestApp with --sqlite and explicit database path
  std::filesystem::path scratch_dir = TestTempDir("sqlite_cli");
  std::filesystem::path db_path = scratch_dir / "cli_test.sqlite";
  _MakeDatabase(db_path);

  {
    TestApp::UserConfig("extensions_enabled = [\"sqlite\"]");
    TestApp t({}, "", {"--sqlite", db_path.string()});
    t.Frames(3);

    assert(t.app->sqlite_mode);
    assert(t.Window().layout.show_sidebar);
    assert(t.Window().layout.show_sidebar_panel);
    assert(t.Window().sidebar_view == SidebarViewKind::PLUGIN_PANEL && t.Window().plugin_panel == "sqlite/explorer");
    assert(SqliteHostApi::HasOpenConnections());

    Editor *ed = t.Window().GetEditor();
    assert(ed != nullptr);
    assert(ed->is_sql_scratch);

    auto runner = ScriptHost::GetUmkaRunner("sqlite");
    if (runner && runner->IsAlive()) {
      t.app->ext_host.CallUmkaOnWindow(&t.Window(), runner, [&]() {
        if (runner->HasEntry("disconnectCurrent")) {
          runner->CallEntry("disconnectCurrent");
        }
      });
    }
  }

  // 2. TestApp with --sqlite without a database path
  {
    TestApp::UserConfig("extensions_enabled = [\"sqlite\"]");
    TestApp t({}, "", {"--sqlite"});
    t.Frames(3);

    assert(t.app->sqlite_mode);
    assert(t.Window().layout.show_sidebar);
    assert(t.Window().layout.show_sidebar_panel);
    assert(t.Window().sidebar_view == SidebarViewKind::PLUGIN_PANEL && t.Window().plugin_panel == "sqlite/explorer");
    Editor *ed = t.Window().GetEditor();
    assert(ed != nullptr);
    assert(ed->is_sql_scratch);
  }
}
REGISTER_TEST(test_app_sqlite_standalone_mode);

void test_sqlite_extension_cli_and_file_association_routing()
{
  // 1. Test opening database file via OpenFile: routes to extension panel (sqlite/explorer)
  std::filesystem::path scratch_dir = TestTempDir("sqlite_routing");
  std::filesystem::path db_path = scratch_dir / "routing.db";
  _MakeDatabase(db_path);

  {
    TestApp::UserConfig("extensions_enabled = [\"sqlite\"]");
    TestApp t;
    OpenFile(t.Window(), db_path.string());
    t.Frames(3);

    // Sidebar should be open and displaying the extension panel
    assert(t.Window().layout.show_sidebar);
    assert(t.Window().layout.show_sidebar_panel);
    assert(t.Window().sidebar_view == SidebarViewKind::PLUGIN_PANEL);
    assert(t.Window().plugin_panel == "sqlite/explorer");

    // An editor query scratchpad tab was opened
    Editor *ed = t.Window().GetEditor();
    assert(ed != nullptr);
    assert(ed->is_sql_scratch);

    // Running query via executeQuery command executes through the extension and opens a TableView
    assert(t.Command("workbench.action.sqlite.executeQuery"));
    t.Frames(3);

    // Verify a table editor was opened with the query results
    bool found_table = false;
    for (const auto &editor : t.app->editor_controller.editors) {
      if (editor->CanShowTable()) {
        found_table = true;
        break;
      }
    }
    assert(found_table);
  }

  // 2. Test CLI flag --sqlite db_path: routes to extension panel
  {
    TestApp::UserConfig("extensions_enabled = [\"sqlite\"]");
    TestApp t({}, "", {"--sqlite", db_path.string()});
    t.Frames(3);

    assert(t.app->sqlite_mode);
    assert(t.Window().layout.show_sidebar);
    assert(t.Window().layout.show_sidebar_panel);
    assert(t.Window().sidebar_view == SidebarViewKind::PLUGIN_PANEL);
    assert(t.Window().plugin_panel == "sqlite/explorer");

    Editor *ed = t.Window().GetEditor();
    assert(ed != nullptr);
    assert(ed->is_sql_scratch);
  }
}
REGISTER_TEST(test_sqlite_extension_cli_and_file_association_routing);

