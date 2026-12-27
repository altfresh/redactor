#pragma once

#include "Basics/RefCnt.hpp"
#include "Capability.hpp"
#include "Basics/Box.hpp"
#include "Basics/Owned.hpp"
#include "sqlite3.h"

#include <string>
#include <string_view>
#include <vector>
#include <cstdint>

struct UmkaRunner;
struct LuaRunner;

struct SqliteDbConn {
  Owned<sqlite3 *, sqlite3_close> db;
  std::string path;
  bool is_open = false;
  // The runner (a plugin's LuaRunner or UmkaRunner) that opened it, or null.
  const void *owner = nullptr;

  SqliteDbConn() = default;
  explicit SqliteDbConn(sqlite3 *d, std::string p, const void *o = nullptr)
    : db(d), path(std::move(p)), is_open(d != nullptr), owner(o) {}

  SqliteDbConn(const SqliteDbConn &) = delete;
  SqliteDbConn &operator=(const SqliteDbConn &) = delete;

  SqliteDbConn(SqliteDbConn &&other) noexcept
    : db(std::move(other.db)), path(std::move(other.path)), is_open(other.is_open), owner(other.owner) {
    other.is_open = false;
    other.owner = nullptr;
  }

  SqliteDbConn &operator=(SqliteDbConn &&other) noexcept {
    if (this != &other) {
      db = std::move(other.db);
      path = std::move(other.path);
      is_open = other.is_open;
      owner = other.owner;
      other.is_open = false;
      other.owner = nullptr;
    }
    return *this;
  }
};

struct SqliteExecResult {
  bool success = false;
  int rows_affected = 0;
  int64_t last_insert_rowid = 0;
  std::string error;
};

struct SqliteColumnDef {
  std::string name;
  std::string type;
  bool not_null = false;
  std::string default_val;
  bool is_pk = false;
};

struct SqliteHostApi {
  // The user's consent, set by the app. Null: nobody can be asked, so nothing is allowed.
  static inline ConsentGate *consent = nullptr;

  // Declared in the manifest and not refused by the user. The handle functions check this: a
  // plugin only has handles after Authorize let it open one.
  static bool Permitted(const UmkaRunner &runner);
  static bool Permitted(const LuaRunner &runner);

  // What open() asks first. The calls are synchronous, so the first one that finds the user
  // unasked starts the prompt and is turned away (ASKING); the plugin can try again after the
  // answer. REFUSED: not declared, or the user said no.
  enum class Access { ALLOWED, ASKING, REFUSED };
  static Access Authorize(const UmkaRunner &runner, void *window);
  static Access Authorize(const LuaRunner &runner, void *window);
  // The error text for an Access other than ALLOWED.
  static const char *Refusal(Access access);

  // Opens or creates a SQLite database. A relative path is inside workspace_root
  // and may not lead out of it; an absolute one is opened where it is. SQL on it
  // reaches no other file (no ATTACH, no VACUUM INTO).
  // Returns handle > 0 on success, or -1 on error.
  static int Open(void *runner_ptr, const std::string &path, const std::string &workspace_root, std::string &err_out);

  // The handle if runner_ptr opened it, else 0, which is never a handle, so
  // every function below treats it as closed. Handles are small sequential
  // numbers: a plugin must not reach a database another plugin opened.
  static int OwnHandle(const void *runner_ptr, int handle);

  // Closes an open database handle.
  static bool Close(int handle);

  // Checks whether a handle is valid and connected.
  static bool IsOpen(int handle);

  // Checks whether any database connections are currently open.
  static bool HasOpenConnections();

  // Returns the last error message for this handle.
  static std::string GetLastError(int handle);

  // Executes DDL/DML statements.
  static SqliteExecResult Execute(int handle, const std::string &sql);

  // Executes a SELECT query and formats the result set as a JSON array string.
  static std::string QueryJson(int handle, const std::string &sql, std::string &err_out);

  // Executes a query (SELECT, PRAGMA, or DDL/DML) and formats tabular results as RFC-4180 CSV string.
  // If the query returns columns, returns formatted CSV.
  // If the query is DDL/DML, executes it, sets rows_out to rows affected, cols_out to 0, and returns "".
  static std::string QueryCsv(int handle, const std::string &sql, std::string &err_out, int &rows_out, int &cols_out);

  // Retrieves the underlying sqlite3* pointer for handle.
  static sqlite3 *GetDb(int handle);

  // Returns names of user tables and views.
  static std::vector<std::string> GetTables(int handle);

  // Returns the DDL SQL string for a table or view.
  static std::string GetTableSchema(int handle, const std::string &table);

  // Returns column information (PRAGMA table_info).
  static std::vector<SqliteColumnDef> GetTableColumns(int handle, const std::string &table);

  // Cleans up all connections owned by runner_ptr.
  static void CleanupRunner(void *runner_ptr);

  // Returns the CSV string of the most recent query across all connections.
  static std::string GetLastResultCsv();

  // Returns the JSON string of the most recent query across all connections.
  static std::string GetLastResultJson();
  // A result table as CSV (first row the column names) to a JSON array of
  // objects, every value a string; for exporting a table that has no stored
  // JSON. Quoted fields may hold commas, quotes and line breaks.
  static std::string CsvToJson(std::string_view csv);

  // Returns names of all user tables and views across all open connections.
  static std::vector<std::string> GetAllOpenTables();

  // Returns names of all columns across all tables in all open connections.
  static std::vector<std::string> GetAllOpenColumns();
};
