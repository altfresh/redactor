#include "benchmark_runner.hpp"
#include "test_common.hpp"
#include "Ext/SqliteHostApi.hpp"
#include "Ext/LuaRunner.hpp"
#include "Ext/LuaHostApi.hpp"
#include "Ext/UmkaRunner.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "sqlite3.h"
#include <string>

// Helper to seed a standard 1,000 row SQLite database
static void SeedSampleDatabase(sqlite3 *db, int count = 1000)
{
  char *err = nullptr;
  sqlite3_exec(db, "CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT, price REAL, quantity INTEGER);", nullptr, nullptr, &err);
  if (err) sqlite3_free(err);

  sqlite3_exec(db, "BEGIN TRANSACTION;", nullptr, nullptr, nullptr);
  sqlite3_stmt *stmt = nullptr;
  sqlite3_prepare_v2(db, "INSERT INTO items (name, price, quantity) VALUES (?, ?, ?);", -1, &stmt, nullptr);
  for (int i = 1; i <= count; ++i) {
    std::string name = "Item_" + std::to_string(i);
    double price = 10.0 + (i % 100) * 0.5;
    int qty = 1 + (i % 20);
    sqlite3_bind_text(stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 2, price);
    sqlite3_bind_int(stmt, 3, qty);
    sqlite3_step(stmt);
    sqlite3_reset(stmt);
  }
  sqlite3_finalize(stmt);
  sqlite3_exec(db, "COMMIT;", nullptr, nullptr, nullptr);
}

// 1. Host-Guest Boundary Overhead: Lua Roundtrip
BENCHMARK_WITH_CONFIG(Ext_Boundary_Lua_Roundtrip, 10, 2)
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "bench_lua_boundary";
  runner->Init("bench.lua");
  runner->RegisterHostModules();

  std::string script = "function noop() end\n";
  runner->LoadScript("bench.lua", script);

  const int calls_per_iter = 10000;

  while (state.KeepRunning()) {
    for (int i = 0; i < calls_per_iter; ++i) {
      runner->CallEntry("noop");
    }
  }

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(calls_per_iter * state.Iterations()) / total_sec, "calls/s");
  }
}

// 2. Host-Guest Boundary Overhead: Umka Roundtrip
BENCHMARK_WITH_CONFIG(Ext_Boundary_Umka_Roundtrip, 10, 2)
{
  UmkaRunner runner;
  runner.plugin_name = "bench_umka_boundary";
  std::string script = "fn noop*() {}\n";
  runner.Init("bench.um", script);
  UmkaHostApi::RegisterCommandsModule(runner);
  runner.Compile();

  const int calls_per_iter = 10000;

  while (state.KeepRunning()) {
    for (int i = 0; i < calls_per_iter; ++i) {
      runner.CallEntry("noop");
    }
  }

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(calls_per_iter * state.Iterations()) / total_sec, "calls/s");
  }
}

// 3. SQLite Query: Native Direct C++ (1,000 Rows)
BENCHMARK_WITH_CONFIG(Sqlite_Query_1k_Native_Direct, 15, 2)
{
  sqlite3 *db = nullptr;
  sqlite3_open(":memory:", &db);
  SeedSampleDatabase(db, 1000);

  const int rows_count = 1000;

  while (state.KeepRunning()) {
    sqlite3_stmt *stmt = nullptr;
    sqlite3_prepare_v2(db, "SELECT id, name, price, quantity FROM items;", -1, &stmt, nullptr);
    int read_rows = 0;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
      int id = sqlite3_column_int(stmt, 0);
      const unsigned char *name = sqlite3_column_text(stmt, 1);
      double price = sqlite3_column_double(stmt, 2);
      int qty = sqlite3_column_int(stmt, 3);
      (void)id; (void)name; (void)price; (void)qty;
      read_rows++;
    }
    sqlite3_finalize(stmt);
    (void)read_rows;
  }

  sqlite3_close(db);

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(rows_count * state.Iterations()) / total_sec, "rows/s");
  }
}

// 4. SQLite Query: Lua Raw Matrix (1,000 Rows)
BENCHMARK_WITH_CONFIG(Sqlite_Query_1k_Lua_RawMatrix, 15, 2)
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "bench_lua_matrix";
  runner->capabilities = CapsOf({"sqlite"}); AllowSqlite();
  runner->Init("bench.lua");
  runner->RegisterHostModules();
  LuaHostApi::SetActiveRunner(runner);

  std::string script = R"(
    local sqlite = require("sqlite")
    local db = 0

    function setup()
      db = sqlite.open(":memory:")
      sqlite.execute(db, "CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT, price REAL, quantity INTEGER);")
      sqlite.execute(db, "BEGIN TRANSACTION;")
      for i = 1, 1000 do
        sqlite.execute(db, "INSERT INTO items (name, price, quantity) VALUES (?, ?, ?);",
          {"Item_" .. i, 10.0 + (i % 100) * 0.5, 1 + (i % 20)})
      end
      sqlite.execute(db, "COMMIT;")
    end

    function runQuery()
      local res = sqlite.query(db, "SELECT id, name, price, quantity FROM items;")
      return #res.rows
    end

    function teardown()
      sqlite.close(db)
    end
  )";
  runner->LoadScript("bench.lua", script);
  runner->CallEntry("setup");

  const int rows_count = 1000;

  while (state.KeepRunning()) {
    runner->CallEntry("runQuery");
  }

  runner->CallEntry("teardown");
  LuaHostApi::SetActiveRunner({});

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(rows_count * state.Iterations()) / total_sec, "rows/s");
  }
}

// 5. SQLite Query: Lua Table Objects (1,000 Rows)
BENCHMARK_WITH_CONFIG(Sqlite_Query_1k_Lua_Objects, 15, 2)
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "bench_lua_objects";
  runner->capabilities = CapsOf({"sqlite"}); AllowSqlite();
  runner->Init("bench.lua");
  runner->RegisterHostModules();
  LuaHostApi::SetActiveRunner(runner);

  std::string script = R"(
    local sqlite = require("sqlite")
    local db = 0

    function setup()
      db = sqlite.open(":memory:")
      sqlite.execute(db, "CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT, price REAL, quantity INTEGER);")
      sqlite.execute(db, "BEGIN TRANSACTION;")
      for i = 1, 1000 do
        sqlite.execute(db, "INSERT INTO items (name, price, quantity) VALUES (?, ?, ?);",
          {"Item_" .. i, 10.0 + (i % 100) * 0.5, 1 + (i % 20)})
      end
      sqlite.execute(db, "COMMIT;")
    end

    function runQuery()
      local items = sqlite.queryObjects(db, "SELECT id, name, price, quantity FROM items;")
      return #items
    end

    function teardown()
      sqlite.close(db)
    end
  )";
  runner->LoadScript("bench.lua", script);
  runner->CallEntry("setup");

  const int rows_count = 1000;

  while (state.KeepRunning()) {
    runner->CallEntry("runQuery");
  }

  runner->CallEntry("teardown");
  LuaHostApi::SetActiveRunner({});

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(rows_count * state.Iterations()) / total_sec, "rows/s");
  }
}

// 6. SQLite Query: Umka JSON Serialization (1,000 Rows)
BENCHMARK_WITH_CONFIG(Sqlite_Query_1k_Umka_Json, 15, 2)
{
  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "bench_umka_json";
  runner->capabilities = CapsOf({"sqlite"}); AllowSqlite();
  ScriptHost::SetActiveRunner(runner);

  std::string script = R"(
    import "sqlite.um"
    var db: int

    fn setup*() {
      db = sqlite::open(":memory:")
      sqlite::execute(db, "CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT, price REAL, quantity INTEGER);")
      sqlite::execute(db, "BEGIN TRANSACTION;")
      for i := 1; i <= 1000; i++ {
        sql := sprintf("INSERT INTO items (name, price, quantity) VALUES ('Item_%d', %.2f, %d);",
          i, 10.0 + (i % 100) * 0.5, 1 + (i % 20))
        sqlite::execute(db, sql)
      }
      sqlite::execute(db, "COMMIT;")
    }

    fn runQuery*() {
      json := sqlite::queryJson(db, "SELECT id, name, price, quantity FROM items;")
    }

    fn teardown*() {
      sqlite::close(db)
    }
  )";

  runner->Init("bench.um", script);
  UmkaHostApi::RegisterSqliteModule(*runner);
  runner->Compile();
  runner->CallEntry("setup");

  const int rows_count = 1000;

  while (state.KeepRunning()) {
    runner->CallEntry("runQuery");
  }

  runner->CallEntry("teardown");
  ScriptHost::SetActiveRunner({});

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(rows_count * state.Iterations()) / total_sec, "rows/s");
  }
}

// 6b. SQLite Query: Umka CSV Serialization (1,000 Rows)
BENCHMARK_WITH_CONFIG(Sqlite_Query_1k_Umka_Csv, 15, 2)
{
  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "bench_umka_csv";
  runner->capabilities = CapsOf({"sqlite"}); AllowSqlite();
  ScriptHost::SetActiveRunner(runner);

  std::string script = R"(
    import "sqlite.um"
    var db: int

    fn setup*() {
      db = sqlite::open(":memory:")
      sqlite::execute(db, "CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT, price REAL, quantity INTEGER);")
      sqlite::execute(db, "BEGIN TRANSACTION;")
      for i := 1; i <= 1000; i++ {
        sql := sprintf("INSERT INTO items (name, price, quantity) VALUES ('Item_%d', %.2f, %d);",
          i, 10.0 + (i % 100) * 0.5, 1 + (i % 20))
        sqlite::execute(db, sql)
      }
      sqlite::execute(db, "COMMIT;")
    }

    fn runQuery*() {
      csv := sqlite::queryCsv(db, "SELECT id, name, price, quantity FROM items;")
    }

    fn teardown*() {
      sqlite::close(db)
    }
  )";

  runner->Init("bench.um", script);
  UmkaHostApi::RegisterSqliteModule(*runner);
  runner->Compile();
  runner->CallEntry("setup");

  const int rows_count = 1000;

  while (state.KeepRunning()) {
    runner->CallEntry("runQuery");
  }

  runner->CallEntry("teardown");
  ScriptHost::SetActiveRunner({});

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(rows_count * state.Iterations()) / total_sec, "rows/s");
  }
}

// 7. TableView CSV Generation: Native C++ (1,000 Rows)
BENCHMARK_WITH_CONFIG(TableView_Build_CSV_Native, 15, 2)
{
  const int rows = 1000;

  while (state.KeepRunning()) {
    std::string csv;
    csv.reserve(rows * 40);
    csv += "id,name,price,quantity\n";
    for (int i = 1; i <= rows; ++i) {
      csv += std::to_string(i);
      csv += ",Item_";
      csv += std::to_string(i);
      csv += ",";
      csv += std::to_string(10.0 + (i % 100) * 0.5);
      csv += ",";
      csv += std::to_string(1 + (i % 20));
      csv += "\n";
    }
  }

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(rows * state.Iterations()) / total_sec, "rows/s");
  }
}

// 8. TableView Presentation: Lua openTable (1,000 Rows)
BENCHMARK_WITH_CONFIG(TableView_OpenTable_Lua, 15, 2)
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "bench_lua_table";
  runner->Init("bench.lua");
  runner->RegisterHostModules();
  LuaHostApi::SetActiveRunner(runner);

  RedactorWindow *fake_win = (RedactorWindow *)0x1000;
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

  // Hook openTable callback
  ScriptHost::SetOpenTableFn([](RedactorWindow*, std::string, std::string) {
    return true;
  });

  std::string script = R"(
    local editor = require("editor")
    function runOpenTable()
      local parts = {"id,name,price,quantity\n"}
      for i = 1, 1000 do
        parts[#parts + 1] = i .. ",Item_" .. i .. "," .. (10.0 + (i % 100) * 0.5) .. "," .. (1 + (i % 20)) .. "\n"
      end
      editor.openTable("BenchView", table.concat(parts))
    end
  )";
  runner->LoadScript("bench.lua", script);

  const int rows = 1000;

  while (state.KeepRunning()) {
    runner->CallEntry("runOpenTable");
  }

  ScriptHost::SetOpenTableFn(nullptr);
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  LuaHostApi::SetActiveRunner({});

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(rows * state.Iterations()) / total_sec, "rows/s");
  }
}

// 9. TableView Presentation: Umka openTable (1,000 Rows)
BENCHMARK_WITH_CONFIG(TableView_OpenTable_Umka, 15, 2)
{
  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "bench_umka_table";
  ScriptHost::SetActiveRunner(runner);

  RedactorWindow *fake_win = (RedactorWindow *)0x1000;
  ScriptHost::SetActiveWindow(fake_win, {}, {}, {}, {});

  ScriptHost::SetOpenTableFn([](RedactorWindow*, std::string, std::string) {
    return true;
  });

  std::string script = R"(
    import "editor.um"
    fn runOpenTable*() {
      csv := "id,name,price,quantity\n"
      for i := 1; i <= 1000; i++ {
        csv += sprintf("%d,Item_%d,%.2f,%d\n", i, i, 10.0 + (i % 100) * 0.5, 1 + (i % 20))
      }
      editor::openTable("BenchView", csv)
    }
  )";
  runner->Init("bench.um", script);
  UmkaHostApi::RegisterEditorModule(*runner);
  runner->Compile();

  const int rows = 1000;

  while (state.KeepRunning()) {
    runner->CallEntry("runOpenTable");
  }

  ScriptHost::SetOpenTableFn(nullptr);
  ScriptHost::SetActiveWindow(nullptr, {}, {}, {}, {});
  ScriptHost::SetActiveRunner({});

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(rows * state.Iterations()) / total_sec, "rows/s");
  }
}

// 10. Schema Introspection: Native C++ (20 Tables)
BENCHMARK_WITH_CONFIG(Sqlite_Schema_Introspect_Native, 15, 2)
{
  sqlite3 *db = nullptr;
  sqlite3_open(":memory:", &db);

  for (int i = 1; i <= 20; ++i) {
    std::string sql = "CREATE TABLE table_" + std::to_string(i) +
      " (id INTEGER PRIMARY KEY, col_a TEXT, col_b REAL, col_c INTEGER, col_d TEXT);";
    sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr);
  }

  while (state.KeepRunning()) {
    sqlite3_stmt *stmt = nullptr;
    sqlite3_prepare_v2(db, "SELECT name FROM sqlite_master WHERE type='table' AND name NOT LIKE 'sqlite_%';", -1, &stmt, nullptr);
    std::vector<std::string> tables;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
      const unsigned char *name = sqlite3_column_text(stmt, 0);
      if (name) tables.push_back((const char*)name);
    }
    sqlite3_finalize(stmt);

    for (const auto &t : tables) {
      std::string pragma = "PRAGMA table_info(" + t + ");";
      sqlite3_stmt *col_stmt = nullptr;
      sqlite3_prepare_v2(db, pragma.c_str(), -1, &col_stmt, nullptr);
      while (sqlite3_step(col_stmt) == SQLITE_ROW) {
        // read columns
      }
      sqlite3_finalize(col_stmt);
    }
  }

  sqlite3_close(db);

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(20 * state.Iterations()) / total_sec, "tables/s");
  }
}

// 11. Schema Introspection: Lua (20 Tables)
BENCHMARK_WITH_CONFIG(Sqlite_Schema_Introspect_Lua, 15, 2)
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = "bench_lua_schema";
  runner->capabilities = CapsOf({"sqlite"}); AllowSqlite();
  runner->Init("bench.lua");
  runner->RegisterHostModules();
  LuaHostApi::SetActiveRunner(runner);

  std::string script = R"(
    local sqlite = require("sqlite")
    local db = 0

    function setup()
      db = sqlite.open(":memory:")
      for i = 1, 20 do
        sqlite.execute(db, "CREATE TABLE table_" .. i .. " (id INTEGER PRIMARY KEY, col_a TEXT, col_b REAL, col_c INTEGER, col_d TEXT);")
      end
    end

    function runIntrospect()
      local tables = sqlite.tables(db)
      for _, t in ipairs(tables) do
        local cols = sqlite.tableInfo(db, t)
      end
      return #tables
    end

    function teardown()
      sqlite.close(db)
    end
  )";
  runner->LoadScript("bench.lua", script);
  runner->CallEntry("setup");

  while (state.KeepRunning()) {
    runner->CallEntry("runIntrospect");
  }

  runner->CallEntry("teardown");
  LuaHostApi::SetActiveRunner({});

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(20 * state.Iterations()) / total_sec, "tables/s");
  }
}

// 12. Schema Introspection: Umka (20 Tables)
BENCHMARK_WITH_CONFIG(Sqlite_Schema_Introspect_Umka, 15, 2)
{
  auto runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = "bench_umka_schema";
  runner->capabilities = CapsOf({"sqlite"}); AllowSqlite();
  ScriptHost::SetActiveRunner(runner);

  std::string script = R"(
    import "sqlite.um"
    var db: int

    fn setup*() {
      db = sqlite::open(":memory:")
      for i := 1; i <= 20; i++ {
        sql := sprintf("CREATE TABLE table_%d (id INTEGER PRIMARY KEY, col_a TEXT, col_b REAL, col_c INTEGER, col_d TEXT);", i)
        sqlite::execute(db, sql)
      }
    }

    fn runIntrospect*() {
      tables := sqlite::getTables(db)
      for i := 0; i < len(tables); i++ {
        ddl := sqlite::getTableSchema(db, tables[i])
      }
    }

    fn teardown*() {
      sqlite::close(db)
    }
  )";

  runner->Init("bench.um", script);
  UmkaHostApi::RegisterSqliteModule(*runner);
  runner->Compile();
  runner->CallEntry("setup");

  while (state.KeepRunning()) {
    runner->CallEntry("runIntrospect");
  }

  runner->CallEntry("teardown");
  ScriptHost::SetActiveRunner({});

  double total_sec = state.TotalSeconds();
  if (total_sec > 0.0) {
    state.SetThroughput((double)(20 * state.Iterations()) / total_sec, "tables/s");
  }
}
