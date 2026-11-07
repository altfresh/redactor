// The Umka plugins' sqlite module (UmkaHostApi, "sqlite.um"): the 'sqlite'
// permission and handle ownership on every function.

#include "test_common.hpp"
#include "Basics/RefCnt.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Ext/UmkaRunner.hpp"
#include "Ext/SqliteHostApi.hpp"
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

namespace {

// Scripts fail a check with exit(), which CallEntry reports as an error.
const char *const UMKA_CHECK = R"UM(
  fn check(ok: bool, what: str) { if !ok { exit(1, what) } }
)UM";

auto _SqliteRunner(const std::string &name, std::vector<std::string> permissions, const std::string &body)
  -> RefCnt<UmkaRunner>
{
  RefCnt<UmkaRunner> runner = RefCnt<UmkaRunner>::Make();
  runner->plugin_name = name;
  runner->capabilities = CapsOf(permissions); AllowSqlite();
  std::string script = std::string("import \"sqlite.um\"\n") + UMKA_CHECK + body;
  assert(runner->Init(name + ".um", script));
  assert(UmkaHostApi::RegisterAllHostModules(*runner));
  if (!runner->Compile()) printf("%s: %s\n", name.c_str(), runner->last_error.c_str());
  assert(runner->last_error.empty());
  return runner;
}

// Runs `fn(handle)` in `runner` as the active plugin; whether every check passed.
bool _Call(const RefCnt<UmkaRunner> &runner, const std::string &fn, int handle)
{
  ScriptHost::SetActiveRunner(runner);
  bool ok = runner->CallEntryWithArgs(fn, {UmkaArg::Int(handle)});
  ScriptHost::SetActiveRunner({});
  if (!ok) printf("%s: %s\n", fn.c_str(), runner->last_error.c_str());
  return ok;
}

// The owner's side: fills its database, and can still use all of it.
const char *const OWNER_SCRIPT = R"UM(
  fn setup*(h: int) {
    check(sqlite::permitted(), "permitted")
    check(sqlite::isOpen(h), "isOpen")
    check(sqlite::execute(h, "CREATE TABLE secrets (v TEXT)").success, "create")
    check(sqlite::execute(h, "INSERT INTO secrets VALUES ('s3cret')").success, "insert")
  }
  fn stillThere*(h: int) {
    check(sqlite::isOpen(h), "isOpen")
    check(sqlite::lastError(h) != "Invalid database handle", "lastError")
    q := sqlite::query(h, "SELECT v FROM secrets")
    check(q.error == "" && q.rows == 1 && q.columns == 1, "query: " + q.error)
    check(sqlite::queryCsv(h, "SELECT v FROM secrets") == "v\ns3cret\n", "queryCsv")
    check(len(sqlite::queryJson(h, "SELECT v FROM secrets")) > 2, "queryJson")
    tables := sqlite::getTables(h)
    check(len(tables) == 1 && tables[0] == "secrets", "getTables")
    check(len(sqlite::getTableSchema(h, "secrets")) > 0, "getTableSchema")
    check(len(sqlite::getTableColumns(h, "secrets")) == 1, "getTableColumns")
    check(sqlite::execute(h, "UPDATE secrets SET v = v").success, "execute")
  }
  fn finish*(h: int) {
    check(sqlite::close(h), "close")
    check(!sqlite::isOpen(h), "closed")
  }
)UM";

} // namespace

// A plugin without the 'sqlite' permission can't open a database, nor reach
// one through a handle another plugin opened, with any function.
void test_umka_sqlite_needs_permission()
{
  RefCnt<UmkaRunner> owner = _SqliteRunner("umka_sqlite_owner", {"sqlite"}, OWNER_SCRIPT);
  std::string err;
  int handle = SqliteHostApi::Open(owner.get(), ":memory:", "", err);
  assert(handle > 0);
  assert(_Call(owner, "setup", handle));

  RefCnt<UmkaRunner> other = _SqliteRunner("umka_sqlite_other", {}, R"UM(
    const denied = "Permission denied: 'sqlite' or 'database' required"
    fn refused*(h: int) {
      check(!sqlite::permitted(), "permitted")
      check(sqlite::open(":memory:") == -1, "open")
      check(!sqlite::isOpen(h), "isOpen")
      check(sqlite::lastError(h) == denied, "lastError")
      r := sqlite::execute(h, "DELETE FROM secrets")
      check(!r.success && r.error == denied, "execute")
      q := sqlite::query(h, "SELECT v FROM secrets")
      check(q.csv == "" && q.rows == 0 && q.error == denied, "query")
      check(sqlite::queryCsv(h, "SELECT v FROM secrets") == "", "queryCsv")
      check(sqlite::queryJson(h, "SELECT v FROM secrets") == "[]", "queryJson")
      check(len(sqlite::getTables(h)) == 0, "getTables")
      check(sqlite::getTableSchema(h, "secrets") == "", "getTableSchema")
      check(len(sqlite::getTableColumns(h, "secrets")) == 0, "getTableColumns")
      check(!sqlite::close(h), "close")
    }
  )UM");
  assert(_Call(other, "refused", handle));

  assert(_Call(owner, "stillThere", handle));
  assert(_Call(owner, "finish", handle));
}
REGISTER_TEST(test_umka_sqlite_needs_permission);

// A plugin with the permission still can't use a handle another plugin opened,
// with any function; the owner still can. A plugin's handles close with it.
void test_umka_sqlite_handle_belongs_to_its_plugin()
{
  RefCnt<UmkaRunner> owner = _SqliteRunner("umka_sqlite_handle_owner", {"sqlite"}, OWNER_SCRIPT);
  std::string err;
  int handle = SqliteHostApi::Open(owner.get(), ":memory:", "", err);
  assert(handle > 0);
  assert(_Call(owner, "setup", handle));

  RefCnt<UmkaRunner> other = _SqliteRunner("umka_sqlite_handle_other", {"sqlite"}, R"UM(
    const invalid = "Invalid or closed sqlite handle"
    fn refused*(h: int) {
      check(sqlite::permitted(), "permitted")
      check(!sqlite::isOpen(h), "isOpen")
      check(sqlite::lastError(h) == "Invalid database handle", "lastError")
      r := sqlite::execute(h, "DELETE FROM secrets")
      check(!r.success && r.error == invalid, "execute: " + r.error)
      q := sqlite::query(h, "SELECT v FROM secrets")
      check(q.csv == "" && q.rows == 0 && q.error == invalid, "query: " + q.error)
      check(sqlite::queryCsv(h, "SELECT v FROM secrets") == "", "queryCsv")
      check(sqlite::queryJson(h, "SELECT v FROM secrets") == "[]", "queryJson")
      check(len(sqlite::getTables(h)) == 0, "getTables")
      check(sqlite::getTableSchema(h, "secrets") == "", "getTableSchema")
      check(len(sqlite::getTableColumns(h, "secrets")) == 0, "getTableColumns")
      check(!sqlite::close(h), "close")

      // its own databases still work
      mine := sqlite::open(":memory:")
      check(mine > 0 && mine != h && sqlite::isOpen(mine), "open")
      check(sqlite::close(mine), "close own")
    }
  )UM");
  assert(_Call(other, "refused", handle));
  assert(_Call(owner, "stillThere", handle));
  assert(SqliteHostApi::IsOpen(handle));

  // Unloading the owner, or reloading it (which makes a new runner), closes its handles.
  owner = RefCnt<UmkaRunner>();
  assert(!SqliteHostApi::IsOpen(handle));
}
REGISTER_TEST(test_umka_sqlite_handle_belongs_to_its_plugin);
