// The Lua plugins' sqlite module (LuaHostApi, "redactor.sqlite"): parameter
// binding, every query shape, errors, and the 'sqlite' permission.

#include "test_common.hpp"
#include "Basics/RefCnt.hpp"
#include "Ext/LuaHostApi.hpp"
#include "Ext/LuaRunner.hpp"
#include "Ext/SqliteHostApi.hpp"
extern "C" {
#include "lua.h"
}
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

namespace {

auto _SqliteRunner(const std::string &name, std::vector<std::string> permissions) -> RefCnt<LuaRunner>
{
  auto runner = RefCnt<LuaRunner>::Make();
  runner->self_ref = runner;
  runner->plugin_name = name;
  runner->capabilities = CapsOf(permissions); AllowSqlite();
  assert(runner->Init(name + ".lua"));
  assert(runner->RegisterHostModules());
  return runner;
}

// Runs `fn` in `runner` as the active plugin; whether it returned without error.
bool _Call(const RefCnt<LuaRunner> &runner, const std::string &fn, const std::vector<std::string> &args = {})
{
  LuaHostApi::SetActiveRunner(runner);
  bool ok = args.empty() ? runner->CallEntry(fn) : runner->CallEntryWithStrArgs(fn, args);
  LuaHostApi::SetActiveRunner({});
  if (!ok) printf("%s: %s\n", fn.c_str(), runner->last_error.c_str());
  return ok;
}

} // namespace

// Positional and named parameters of every Lua type, and what each query
// function gives back.
void test_lua_sqlite_binds_and_queries()
{
  RefCnt<LuaRunner> runner = _SqliteRunner("lua_sqlite", {"sqlite"});
  assert(runner->LoadScript("lua_sqlite.lua", R"LUA(
    local sqlite = require("redactor.sqlite")

    function check()
      assert(sqlite.permitted())
      local db = sqlite.open(":memory:")
      assert(db > 0 and sqlite.isOpen(db))

      local r = sqlite.execute(db, "CREATE TABLE t (id INTEGER PRIMARY KEY, name TEXT, price REAL, ok INTEGER, note TEXT)")
      assert(r.success, r.error)

      -- positional, then named with and without the ':' and with '@' / '$'
      r = sqlite.execute(db, "INSERT INTO t (name, price, ok, note) VALUES (?, ?, ?, ?)", {"apple", 1.5, true, "a\0b"})
      assert(r.success and r.rows_affected == 1 and r.last_insert_rowid == 1, r.error)
      r = sqlite.execute(db, "INSERT INTO t (name, price, ok) VALUES (:name, :price, :ok)", {name = "pear", price = 2, ok = false})
      assert(r.success and r.last_insert_rowid == 2, r.error)
      r = sqlite.execute(db, "INSERT INTO t (name, price) VALUES (@n, $p)", {["@n"] = "plum", ["$p"] = 3.25})
      assert(r.success and r.last_insert_rowid == 3, r.error)
      -- a parameter the statement doesn't have is skipped
      r = sqlite.execute(db, "INSERT INTO t (name) VALUES (:name)", {name = "fig", unused = 1})
      assert(r.success, r.error)

      -- query: columns, then rows of values by type (NULL is nil)
      local q = sqlite.query(db, "SELECT id, name, price, ok, note FROM t WHERE id <= ? ORDER BY id", {3})
      assert(q.error == "", q.error)
      assert(#q.columns == 5 and q.columns[1] == "id" and q.columns[5] == "note")
      assert(#q.rows == 3)
      assert(q.rows[1][1] == 1 and math.type(q.rows[1][1]) == "integer")
      assert(q.rows[1][2] == "apple" and q.rows[1][3] == 1.5 and q.rows[1][4] == 1)
      assert(q.rows[1][5] == "a\0b")  -- text with a NUL byte keeps its length
      assert(q.rows[2][3] == 2 and q.rows[2][4] == 0 and q.rows[2][5] == nil)
      assert(q.rows[3][3] == 3.25 and q.rows[3][4] == nil)

      local objs = sqlite.queryObjects(db, "SELECT name, price FROM t WHERE name = :n", {n = "pear"})
      assert(#objs == 1 and objs[1].name == "pear" and objs[1].price == 2)

      local json, jerr = sqlite.queryJson(db, "SELECT id, name FROM t WHERE id = 1")
      assert(jerr == nil, jerr)
      assert(json:find('"name"') and json:find('"apple"'), json)

      local csv, rows, cols, cerr = sqlite.queryCsv(db, "SELECT id, name FROM t ORDER BY id")
      assert(cerr == nil, cerr)
      assert(rows == 4 and cols == 2, tostring(rows) .. " " .. tostring(cols))
      assert(csv:find("apple") and csv:find("fig"), csv)

      local tables = sqlite.tables(db)
      assert(#tables == 1 and tables[1] == "t")
      assert(sqlite.schema(db, "t"):find("CREATE TABLE t"))
      local info = sqlite.tableInfo(db, "t")
      assert(#info == 5 and info[1].name == "id" and info[1].is_pk and info[2].type == "TEXT")

      -- errors: bad SQL with and without parameters, and in queries
      r = sqlite.execute(db, "INSERT INTO nowhere VALUES (1)")
      assert(not r.success and r.error:find("nowhere"), r.error)
      r = sqlite.execute(db, "INSERT INTO nowhere VALUES (?)", {1})
      assert(not r.success and r.error:find("nowhere"), r.error)
      r = sqlite.execute(db, "INSERT INTO t (id, name) VALUES (?, ?)", {1, "dup"})
      assert(not r.success and r.error ~= "")
      q = sqlite.query(db, "SELECT * FROM nowhere")
      assert(q.error:find("nowhere") and #q.rows == 0)
      assert(#sqlite.queryObjects(db, "SELECT * FROM nowhere") == 0)
      assert(sqlite.lastError(db):find("nowhere"))

      -- a closed handle
      assert(sqlite.close(db))
      assert(not sqlite.isOpen(db))
      assert(not sqlite.close(db))
      r = sqlite.execute(db, "SELECT 1")
      assert(not r.success and r.error:find("handle"))
      r = sqlite.execute(db, "SELECT ?", {1})
      assert(not r.success and r.error:find("handle"))
      q = sqlite.query(db, "SELECT 1")
      assert(q.error:find("handle"))
      assert(#sqlite.queryObjects(db, "SELECT 1") == 0)
      assert(sqlite.lastError(db):find("handle"))
      return true
    end
  )LUA"));
  assert(_Call(runner, "check"));
  SqliteHostApi::CleanupRunner(runner.get());
}
REGISTER_TEST(test_lua_sqlite_binds_and_queries);

// A plugin without the 'sqlite' permission can't open a database, nor reach
// one through a handle another plugin opened.
void test_lua_sqlite_needs_permission()
{
  RefCnt<LuaRunner> owner = _SqliteRunner("lua_sqlite_owner", {"sqlite"});
  assert(owner->LoadScript("owner.lua", R"LUA(
    local sqlite = require("redactor.sqlite")
    handle = 0
    function open()
      handle = sqlite.open(":memory:")
      assert(handle > 0)
      assert(sqlite.execute(handle, "CREATE TABLE secrets (v TEXT); INSERT INTO secrets VALUES ('s3cret')").success)
      return true
    end
    function still_there()
      assert(sqlite.isOpen(handle))
      local q = sqlite.query(handle, "SELECT v FROM secrets")
      assert(#q.rows == 1, q.error)
      return true
    end
  )LUA"));
  assert(_Call(owner, "open"));
  int handle = -1;
  {
    LuaHostApi::SetActiveRunner(owner);
    lua_State *L = owner->L;
    lua_getglobal(L, "handle");
    handle = (int)lua_tointeger(L, -1);
    lua_pop(L, 1);
    LuaHostApi::SetActiveRunner({});
  }
  assert(handle > 0);

  RefCnt<LuaRunner> other = _SqliteRunner("lua_sqlite_other", {});
  assert(other->LoadScript("other.lua", R"LUA(
    local sqlite = require("redactor.sqlite")
    function check(h)
      h = tonumber(h)
      assert(not sqlite.permitted())
      local db, err = sqlite.open(":memory:")
      assert(db == -1 and err:find("Permission"))

      local r = sqlite.execute(h, "DELETE FROM secrets")
      assert(not r.success and r.error:find("Permission"))
      r = sqlite.execute(h, "DELETE FROM secrets", {})
      assert(not r.success and r.error:find("Permission"))
      local q = sqlite.query(h, "SELECT v FROM secrets")
      assert(#q.rows == 0 and q.error:find("Permission"))
      assert(#sqlite.queryObjects(h, "SELECT v FROM secrets") == 0)
      local csv, rows, cols, cerr = sqlite.queryCsv(h, "SELECT v FROM secrets")
      assert(csv == "" and cerr:find("Permission"))

      -- the rest of the module is held to the same permission
      local json, jerr = sqlite.queryJson(h, "SELECT v FROM secrets")
      assert(not json:find("s3cret"), "queryJson read another plugin's database")
      assert(jerr and jerr:find("Permission"))
      assert(#sqlite.tables(h) == 0)
      assert(sqlite.schema(h, "secrets") == "")
      assert(#sqlite.tableInfo(h, "secrets") == 0)
      assert(not sqlite.isOpen(h))
      assert(sqlite.lastError(h):find("Permission"))
      assert(not sqlite.close(h))
      return true
    end
  )LUA"));
  assert(_Call(other, "check", {std::to_string(handle)}));
  assert(_Call(owner, "still_there"));
  SqliteHostApi::CleanupRunner(owner.get());
}
REGISTER_TEST(test_lua_sqlite_needs_permission);

// A plugin with the permission still can't use a handle another plugin opened,
// with any function; the owner still can. A plugin's handles close with it.
void test_lua_sqlite_handle_belongs_to_its_plugin()
{
  RefCnt<LuaRunner> owner = _SqliteRunner("lua_sqlite_handle_owner", {"sqlite"});
  assert(owner->LoadScript("owner.lua", R"LUA(
    local sqlite = require("redactor.sqlite")
    function setup(h)
      h = tonumber(h)
      assert(sqlite.execute(h, "CREATE TABLE secrets (v TEXT); INSERT INTO secrets VALUES ('s3cret')").success)
      return true
    end
    function still_there(h)
      h = tonumber(h)
      assert(sqlite.isOpen(h))
      assert(not sqlite.lastError(h):find("handle"))
      assert(sqlite.execute(h, "UPDATE secrets SET v = v").success)
      assert(sqlite.execute(h, "UPDATE secrets SET v = ?", {"s3cret"}).success)
      local q = sqlite.query(h, "SELECT v FROM secrets")
      assert(#q.rows == 1 and q.rows[1][1] == "s3cret", q.error)
      local objs = sqlite.queryObjects(h, "SELECT v FROM secrets")
      assert(#objs == 1 and objs[1].v == "s3cret")
      local csv, rows, cols, cerr = sqlite.queryCsv(h, "SELECT v FROM secrets")
      assert(cerr == nil and rows == 1 and csv:find("s3cret"), cerr)
      local json, jerr = sqlite.queryJson(h, "SELECT v FROM secrets")
      assert(jerr == nil and json:find("s3cret"), jerr)
      assert(#sqlite.tables(h) == 1)
      assert(sqlite.schema(h, "secrets"):find("CREATE TABLE"))
      assert(#sqlite.tableInfo(h, "secrets") == 1)
      return true
    end
  )LUA"));
  std::string err;
  int handle = SqliteHostApi::Open(owner.get(), ":memory:", "", err);
  assert(handle > 0);
  assert(_Call(owner, "setup", {std::to_string(handle)}));

  RefCnt<LuaRunner> other = _SqliteRunner("lua_sqlite_handle_other", {"sqlite"});
  assert(other->LoadScript("other.lua", R"LUA(
    local sqlite = require("redactor.sqlite")
    function check(h)
      h = tonumber(h)
      assert(sqlite.permitted())
      assert(not sqlite.isOpen(h))
      assert(sqlite.lastError(h):find("handle"))
      local r = sqlite.execute(h, "DELETE FROM secrets")
      assert(not r.success and r.error:find("handle"), r.error)
      r = sqlite.execute(h, "DELETE FROM secrets", {})
      assert(not r.success and r.error:find("handle"), r.error)
      local q = sqlite.query(h, "SELECT v FROM secrets")
      assert(#q.rows == 0 and q.error:find("handle"))
      assert(#sqlite.queryObjects(h, "SELECT v FROM secrets") == 0)
      local csv, rows, cols, cerr = sqlite.queryCsv(h, "SELECT v FROM secrets")
      assert(csv == "" and cerr:find("handle"))
      local json, jerr = sqlite.queryJson(h, "SELECT v FROM secrets")
      assert(json == "[]" and jerr:find("handle"), json)
      assert(#sqlite.tables(h) == 0)
      assert(sqlite.schema(h, "secrets") == "")
      assert(#sqlite.tableInfo(h, "secrets") == 0)
      assert(not sqlite.close(h))

      -- its own databases still work
      local mine = sqlite.open(":memory:")
      assert(mine > 0 and mine ~= h and sqlite.isOpen(mine))
      assert(sqlite.close(mine))
      return true
    end
  )LUA"));
  assert(_Call(other, "check", {std::to_string(handle)}));
  assert(_Call(owner, "still_there", {std::to_string(handle)}));
  assert(SqliteHostApi::IsOpen(handle));

  // Unloading the owner, or reloading it (which makes a new runner), closes its handles.
  owner = RefCnt<LuaRunner>();
  assert(!SqliteHostApi::IsOpen(handle));
}
REGISTER_TEST(test_lua_sqlite_handle_belongs_to_its_plugin);

// Exporting a table without stored JSON goes through its CSV: quoted commas,
// quotes and line breaks stay inside their value, and JSON escapes them.
void test_sqlite_csv_to_json()
{
  std::string json = SqliteHostApi::CsvToJson("name,note\r\n\"Doe, J\",\"said \"\"hi\"\"\nthen \\left\"\nbob,\n");
  assert(json == "[\n  {\"name\": \"Doe, J\", \"note\": \"said \\\"hi\\\"\\nthen \\\\left\"},\n  {\"name\": \"bob\", \"note\": \"\"}\n]\n");
  assert(SqliteHostApi::CsvToJson("a,b\n") == "[]\n");   // columns, no rows
  assert(SqliteHostApi::CsvToJson("") == "");
  // A short row fills the missing values with "".
  assert(SqliteHostApi::CsvToJson("a,b\n1") == "[\n  {\"a\": \"1\", \"b\": \"\"}\n]\n");
}
REGISTER_TEST(test_sqlite_csv_to_json);
