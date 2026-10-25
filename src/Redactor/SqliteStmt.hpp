#pragma once

#include "Basics/Owned.hpp"
#include "sqlite3.h"

// Owns an SQLite database connection (sqlite3*) and closes it.
using SqliteDb = Owned<sqlite3 *, sqlite3_close>;

// RAII wrapper for an SQLite prepared statement (sqlite3_stmt*).
// Ensures sqlite3_finalize is always called upon scope exit, preventing statement leaks.
struct SqliteStmt
{
  sqlite3_stmt *stmt = nullptr;

  SqliteStmt() = default;
  explicit SqliteStmt(sqlite3_stmt *s) : stmt(s) {}

  ~SqliteStmt()
  {
    if (stmt) {
      sqlite3_finalize(stmt);
      stmt = nullptr;
    }
  }

  // Move-only semantics
  SqliteStmt(const SqliteStmt &) = delete;
  SqliteStmt &operator=(const SqliteStmt &) = delete;

  SqliteStmt(SqliteStmt &&other) noexcept : stmt(other.stmt)
  {
    other.stmt = nullptr;
  }

  SqliteStmt &operator=(SqliteStmt &&other) noexcept
  {
    if (this != &other) {
      if (stmt) sqlite3_finalize(stmt);
      stmt = other.stmt;
      other.stmt = nullptr;
    }
    return *this;
  }

  operator sqlite3_stmt*() const { return stmt; }
  sqlite3_stmt *get() const { return stmt; }

  // Returns pointer to internal stmt pointer for sqlite3_prepare_v2.
  // Finalizes any previously prepared statement.
  sqlite3_stmt **ptr()
  {
    if (stmt) {
      sqlite3_finalize(stmt);
      stmt = nullptr;
    }
    return &stmt;
  }

  int Step() { return stmt ? sqlite3_step(stmt) : SQLITE_ERROR; }
  int Reset() { return stmt ? sqlite3_reset(stmt) : SQLITE_ERROR; }
  int ClearBindings() { return stmt ? sqlite3_clear_bindings(stmt) : SQLITE_ERROR; }

  bool operator!() const { return stmt == nullptr; }
  explicit operator bool() const { return stmt != nullptr; }

  // Explicitly finalize before scope exit if needed
  void Finalize()
  {
    if (stmt) {
      sqlite3_finalize(stmt);
      stmt = nullptr;
    }
  }

  // Factory helper
  static auto Prepare(sqlite3 *db, const char *sql) -> SqliteStmt
  {
    sqlite3_stmt *s = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &s, nullptr) != SQLITE_OK) {
      return SqliteStmt(nullptr);
    }
    return SqliteStmt(s);
  }
};

// RAII wrapper for an SQLite error string allocated by sqlite3_exec or sqlite3_errmsg.
struct SqliteErrMsg
{
  char *msg = nullptr;

  SqliteErrMsg() = default;
  ~SqliteErrMsg()
  {
    if (msg) {
      sqlite3_free(msg);
      msg = nullptr;
    }
  }

  SqliteErrMsg(const SqliteErrMsg &) = delete;
  SqliteErrMsg &operator=(const SqliteErrMsg &) = delete;

  SqliteErrMsg(SqliteErrMsg &&other) noexcept : msg(other.msg)
  {
    other.msg = nullptr;
  }

  SqliteErrMsg &operator=(SqliteErrMsg &&other) noexcept
  {
    if (this != &other) {
      if (msg) sqlite3_free(msg);
      msg = other.msg;
      other.msg = nullptr;
    }
    return *this;
  }

  char **ptr()
  {
    if (msg) {
      sqlite3_free(msg);
      msg = nullptr;
    }
    return &msg;
  }

  const char *get() const { return msg ? msg : ""; }
  explicit operator bool() const { return msg != nullptr; }
};
