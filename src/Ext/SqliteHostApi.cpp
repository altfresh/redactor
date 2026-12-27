#include "SqliteHostApi.hpp"
#include "UmkaRunner.hpp"
#include "LuaRunner.hpp"
#include "Doctor/Doctor.hpp"
#include "TextEngine/Csv.hpp"
#include "Basics/Owned.hpp"

#include <filesystem>
#include <mutex>
#include <unordered_map>
#include <algorithm>

namespace {
  using SqliteStmtOwned = Owned<sqlite3_stmt *, sqlite3_finalize>;

  std::mutex g_sqlite_mutex;
  int g_next_handle = 1;
  std::unordered_map<int, RefCnt<SqliteDbConn>> g_connections;
  std::unordered_map<const void *, std::vector<int>> g_runner_connections;
  std::string g_last_query_csv;
  std::string g_last_query_json;

  std::string EscapeJson(std::string_view s)
  {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
      switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
          if ((unsigned char)c < 0x20) {
            char buf[8];
            snprintf(buf, sizeof(buf), "\\u%04x", (unsigned int)(unsigned char)c);
            out += buf;
          } else {
            out += c;
          }
          break;
      }
    }
    return out;
  }
}

static bool _Permitted(bool declared, const std::string &plugin)
{
  return declared && SqliteHostApi::consent &&
         SqliteHostApi::consent->GrantOf(plugin, Capability::SQLITE) != ConsentGate::Grant::DENIED;
}

static SqliteHostApi::Access _Authorize(bool declared, const std::string &plugin, void *window)
{
  using Access = SqliteHostApi::Access;
  if (!_Permitted(declared, plugin)) return Access::REFUSED;
  switch (SqliteHostApi::consent->Request(window, plugin, Capability::SQLITE)) {
  case ConsentGate::Grant::GRANTED: return Access::ALLOWED;
  case ConsentGate::Grant::DENIED: return Access::REFUSED;
  default: return Access::ASKING;
  }
}

bool SqliteHostApi::Permitted(const UmkaRunner &runner)
{
  return _Permitted(runner.Has(Capability::SQLITE), runner.plugin_name);
}

bool SqliteHostApi::Permitted(const LuaRunner &runner)
{
  return _Permitted(runner.Has(Capability::SQLITE), runner.plugin_name);
}

SqliteHostApi::Access SqliteHostApi::Authorize(const UmkaRunner &runner, void *window)
{
  return _Authorize(runner.Has(Capability::SQLITE), runner.plugin_name, window);
}

SqliteHostApi::Access SqliteHostApi::Authorize(const LuaRunner &runner, void *window)
{
  return _Authorize(runner.Has(Capability::SQLITE), runner.plugin_name, window);
}

const char *SqliteHostApi::Refusal(Access access)
{
  if (access == Access::ASKING) return "Waiting for the user to allow this plugin to use SQLite; try again after they answer";
  return "Permission denied: 'sqlite' or 'database' permission required, and the user must allow it";
}

// What SQL a plugin runs may not reach files other than the one it opened:
// ATTACH opens (and creates) any file, VACUUM INTO writes one, and two pragmas
// move where SQLite keeps its temporary files, for every connection.
static int PluginSqlAuthorizer(void *, int action, const char *arg1, const char *, const char *, const char *)
{
  if (action == SQLITE_ATTACH || action == SQLITE_DETACH) return SQLITE_DENY;
  if (action == SQLITE_PRAGMA && arg1 &&
      (sqlite3_stricmp(arg1, "temp_store_directory") == 0 || sqlite3_stricmp(arg1, "data_store_directory") == 0)) {
    return SQLITE_DENY;
  }
  return SQLITE_OK;
}

// Where a plugin's database goes, or an error. A relative path is inside the
// workspace and stays there: no `..` out of it, no symlinked directory that
// leads out (checked before any directory is made, and again after). Missing
// directories are made only there. An absolute path is the user's choice of
// file (`redactor --sqlite <file>`, a .db opened from the tree, a path typed in
// the SQLite panel) and is opened where it is, with nothing created on the way.
static bool ResolvePluginDbPath(const std::string &path, const std::string &workspace_root, std::string &full_path, std::string &err_out)
{
  namespace fs = std::filesystem;
  if (path.empty()) {
    err_out = "Database path cannot be empty";
    return false;
  }
  if (path.find('\0') != std::string::npos) {
    err_out = "Invalid database path";
    return false;
  }
  fs::path p(path);
  if (p.is_absolute()) {
    full_path = p.lexically_normal().string();
    return true;
  }
  if (p.has_root_name() || p.has_root_directory()) {
    err_out = "Invalid database path";
    return false;
  }
  if (workspace_root.empty()) {
    err_out = "A relative database path needs an open workspace";
    return false;
  }
  for (const fs::path &part : p) {
    if (part == "..") {
      err_out = "The database path leads out of the workspace";
      return false;
    }
  }
  std::error_code ec;
  fs::path root = fs::weakly_canonical(fs::path(workspace_root), ec);
  if (ec) {
    err_out = "The workspace folder can't be read";
    return false;
  }
  fs::path joined = (fs::path(workspace_root) / p).lexically_normal();
  auto inside = [&](const fs::path &dir) {
    std::error_code canon_ec;
    fs::path real = fs::weakly_canonical(dir, canon_ec);
    if (canon_ec) return false;
    fs::path rel = real.lexically_relative(root);
    return !rel.empty() && *rel.begin() != "..";
  };
  // A symlink at the database's own name is refused by SQLITE_OPEN_NOFOLLOW.
  if (!inside(joined.parent_path())) {
    err_out = "The database path leads out of the workspace";
    return false;
  }
  fs::create_directories(joined.parent_path(), ec);
  if (!inside(joined.parent_path())) {
    err_out = "The database path leads out of the workspace";
    return false;
  }
  full_path = joined.string();
  return true;
}

int SqliteHostApi::Open(void *runner_ptr, const std::string &path, const std::string &workspace_root, std::string &err_out)
{
  std::string full_path = path;
  int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
  if (path != ":memory:") {
    if (!ResolvePluginDbPath(path, workspace_root, full_path, err_out)) return -1;
    // Inside the workspace a symlink at the name could lead anywhere; a file
    // the user chose by its full path may well be a link they made.
    if (!std::filesystem::path(path).is_absolute()) flags |= SQLITE_OPEN_NOFOLLOW;
  }

  Owned<sqlite3 *, sqlite3_close> db;
  int rc = sqlite3_open_v2(full_path.c_str(), db.Out(), flags, nullptr);
  if (rc != SQLITE_OK) {
    err_out = db ? sqlite3_errmsg(db) : "Failed to open sqlite database";
    return -1;
  }
  // Two locks on other files, either enough alone: no database can be
  // attached, and the authorizer refuses ATTACH and VACUUM INTO. Defensive
  // mode stops SQL from corrupting the file through writable_schema and the
  // like; untrusted schema stops a crafted database's views and triggers from
  // calling functions with side effects.
  sqlite3_limit(db, SQLITE_LIMIT_ATTACHED, 0);
  sqlite3_set_authorizer(db, PluginSqlAuthorizer, nullptr);
  sqlite3_db_config(db, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr);
  sqlite3_db_config(db, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, nullptr);
  sqlite3_db_config(db, SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION, 0, nullptr);

  std::lock_guard<std::mutex> lock(g_sqlite_mutex);
  int handle = g_next_handle++;
  auto conn = RefCnt<SqliteDbConn>::Make(db.Release(), full_path, runner_ptr);
  g_connections[handle] = conn;
  if (runner_ptr) {
    g_runner_connections[runner_ptr].push_back(handle);
  }
  return handle;
}

int SqliteHostApi::OwnHandle(const void *runner_ptr, int handle)
{
  if (!runner_ptr) return 0;
  std::lock_guard<std::mutex> lock(g_sqlite_mutex);
  auto it = g_connections.find(handle);
  if (it == g_connections.end() || !it->second || it->second->owner != runner_ptr) return 0;
  return handle;
}

bool SqliteHostApi::Close(int handle)
{
  std::lock_guard<std::mutex> lock(g_sqlite_mutex);
  auto it = g_connections.find(handle);
  if (it == g_connections.end()) return false;
  if (it->second && it->second->owner) {
    auto owned = g_runner_connections.find(it->second->owner);
    if (owned != g_runner_connections.end()) {
      std::vector<int> &handles = owned->second;
      handles.erase(std::remove(handles.begin(), handles.end(), handle), handles.end());
      if (handles.empty()) g_runner_connections.erase(owned);
    }
  }
  g_connections.erase(it);
  return true;
}

bool SqliteHostApi::IsOpen(int handle)
{
  std::lock_guard<std::mutex> lock(g_sqlite_mutex);
  auto it = g_connections.find(handle);
  return it != g_connections.end() && it->second && it->second->is_open;
}

bool SqliteHostApi::HasOpenConnections()
{
  std::lock_guard<std::mutex> lock(g_sqlite_mutex);
  for (const auto &[h, conn] : g_connections) {
    if (conn && conn->is_open) return true;
  }
  return false;
}

std::string SqliteHostApi::GetLastError(int handle)
{
  sqlite3 *db = GetDb(handle);
  if (!db) return "Invalid database handle";
  const char *msg = sqlite3_errmsg(db);
  return msg ? msg : "";
}

SqliteExecResult SqliteHostApi::Execute(int handle, const std::string &sql)
{
  SqliteExecResult result;
  sqlite3 *db = GetDb(handle);
  if (!db) {
    result.error = "Invalid or closed sqlite handle";
    return result;
  }

  Owned<char *, [](char *msg) { sqlite3_free(msg); }> errmsg;
  int rc = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, errmsg.Out());
  if (rc != SQLITE_OK) {
    result.error = errmsg ? errmsg.get() : sqlite3_errmsg(db);
    return result;
  }

  result.success = true;
  result.rows_affected = sqlite3_changes(db);
  result.last_insert_rowid = sqlite3_last_insert_rowid(db);
  return result;
}

std::string SqliteHostApi::QueryJson(int handle, const std::string &sql, std::string &err_out)
{
  sqlite3 *db = GetDb(handle);
  if (!db) {
    err_out = "Invalid or closed sqlite handle";
    return "[]";
  }

  SqliteStmtOwned stmt;
  int rc = sqlite3_prepare_v2(db, sql.c_str(), -1, stmt.Out(), nullptr);
  if (rc != SQLITE_OK) {
    err_out = sqlite3_errmsg(db);
    return "[]";
  }

  int cols = sqlite3_column_count(stmt);
  std::vector<std::string> col_names(cols);
  for (int i = 0; i < cols; i++) {
    const char *name = sqlite3_column_name(stmt, i);
    col_names[i] = name ? name : "";
  }

  std::string json = "[\n";
  int row_count = 0;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    if (row_count > 0) json += ",\n";
    json += "  {";
    for (int i = 0; i < cols; i++) {
      if (i > 0) json += ", ";
      json += "\"" + EscapeJson(col_names[i]) + "\": ";
      int type = sqlite3_column_type(stmt, i);
      if (type == SQLITE_NULL) {
        json += "null";
      } else if (type == SQLITE_INTEGER) {
        json += std::to_string(sqlite3_column_int64(stmt, i));
      } else if (type == SQLITE_FLOAT) {
        char buf[64];
        snprintf(buf, sizeof(buf), "%g", sqlite3_column_double(stmt, i));
        json += buf;
      } else {
        const unsigned char *text = sqlite3_column_text(stmt, i);
        json += "\"" + EscapeJson(text ? (const char*)text : "") + "\"";
      }
    }
    json += "}";
    row_count++;
  }
  json += "\n]";

  {
    std::lock_guard<std::mutex> lock(g_sqlite_mutex);
    g_last_query_json = json;
  }
  return json;
}

std::string SqliteHostApi::QueryCsv(int handle, const std::string &sql, std::string &err_out, int &rows_out, int &cols_out)
{
  rows_out = 0;
  cols_out = 0;
  sqlite3 *db = GetDb(handle);
  if (!db) {
    err_out = "Invalid or closed sqlite handle";
    return "";
  }

  const char *tail = sql.c_str();
  std::string last_csv;
  int total_rows_affected = 0;
  bool had_select = false;

  while (tail && *tail) {
    while (*tail && (std::isspace((unsigned char)*tail) || *tail == ';')) {
      tail++;
    }
    if (!*tail) break;

    SqliteStmtOwned stmt;
    const char *next_tail = nullptr;
    int rc = sqlite3_prepare_v2(db, tail, -1, stmt.Out(), &next_tail);
    if (rc != SQLITE_OK) {
      err_out = sqlite3_errmsg(db);
      return "";
    }
    tail = next_tail;
    if (!stmt) continue;

    int cols = sqlite3_column_count(stmt);
    if (cols == 0) {
      int step_rc = sqlite3_step(stmt);
      stmt.Reset();
      if (step_rc != SQLITE_DONE && step_rc != SQLITE_ROW && step_rc != SQLITE_OK) {
        err_out = sqlite3_errmsg(db);
        return "";
      }
      total_rows_affected += sqlite3_changes(db);
    } else {
      had_select = true;
      cols_out = cols;
      last_csv.clear();
      for (int i = 0; i < cols; i++) {
        const char *name = sqlite3_column_name(stmt, i);
        last_csv += CsvQuote(name ? name : "", ',');
        if (i < cols - 1) last_csv += ",";
      }
      last_csv += "\n";

      int row_count = 0;
      while (sqlite3_step(stmt) == SQLITE_ROW) {
        for (int i = 0; i < cols; i++) {
          const unsigned char *text = sqlite3_column_text(stmt, i);
          last_csv += CsvQuote(text ? (const char *)text : "", ',');
          if (i < cols - 1) last_csv += ",";
        }
        last_csv += "\n";
        row_count++;
      }
      rows_out = row_count;
    }
  }

  if (!had_select) {
    rows_out = total_rows_affected;
    cols_out = 0;
    return "";
  }
  {
    std::lock_guard<std::mutex> lock(g_sqlite_mutex);
    g_last_query_csv = last_csv;
  }
  return last_csv;
}

sqlite3 *SqliteHostApi::GetDb(int handle)
{
  std::lock_guard<std::mutex> lock(g_sqlite_mutex);
  auto it = g_connections.find(handle);
  if (it != g_connections.end() && it->second && it->second->is_open) {
    return it->second->db;
  }
  return nullptr;
}

std::vector<std::string> SqliteHostApi::GetTables(int handle)
{
  std::vector<std::string> list;
  sqlite3 *db = GetDb(handle);
  if (!db) return list;

  SqliteStmtOwned stmt;
  const char *q = "SELECT name FROM sqlite_schema WHERE type IN ('table', 'view') AND name NOT LIKE 'sqlite_%' ORDER BY name;";
  if (sqlite3_prepare_v2(db, q, -1, stmt.Out(), nullptr) == SQLITE_OK) {
    while (sqlite3_step(stmt) == SQLITE_ROW) {
      const unsigned char *name = sqlite3_column_text(stmt, 0);
      if (name) list.push_back((const char *)name);
    }
  }
  return list;
}

std::string SqliteHostApi::GetTableSchema(int handle, const std::string &table)
{
  sqlite3 *db = GetDb(handle);
  if (!db) return "";

  SqliteStmtOwned stmt;
  const char *q = "SELECT sql FROM sqlite_schema WHERE type IN ('table', 'view') AND name = ?;";
  std::string sql;
  if (sqlite3_prepare_v2(db, q, -1, stmt.Out(), nullptr) == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, table.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(stmt) == SQLITE_ROW) {
      const unsigned char *s = sqlite3_column_text(stmt, 0);
      if (s) sql = (const char *)s;
    }
  }
  return sql;
}

std::vector<SqliteColumnDef> SqliteHostApi::GetTableColumns(int handle, const std::string &table)
{
  std::vector<SqliteColumnDef> cols;
  sqlite3 *db = GetDb(handle);
  if (!db) return cols;

  std::string clean_table = table;
  clean_table.erase(std::remove(clean_table.begin(), clean_table.end(), '"'), clean_table.end());
  clean_table.erase(std::remove(clean_table.begin(), clean_table.end(), ';'), clean_table.end());

  std::string q = "PRAGMA table_info(\"" + clean_table + "\");";
  SqliteStmtOwned stmt;
  if (sqlite3_prepare_v2(db, q.c_str(), -1, stmt.Out(), nullptr) == SQLITE_OK) {
    while (sqlite3_step(stmt) == SQLITE_ROW) {
      SqliteColumnDef col;
      const unsigned char *name = sqlite3_column_text(stmt, 1);
      const unsigned char *type = sqlite3_column_text(stmt, 2);
      int notnull = sqlite3_column_int(stmt, 3);
      const unsigned char *dflt = sqlite3_column_text(stmt, 4);
      int pk = sqlite3_column_int(stmt, 5);

      col.name = name ? (const char*)name : "";
      col.type = type ? (const char*)type : "";
      col.not_null = notnull != 0;
      col.default_val = dflt ? (const char*)dflt : "";
      col.is_pk = pk > 0;
      cols.push_back(std::move(col));
    }
  }
  return cols;
}

void SqliteHostApi::CleanupRunner(void *runner_ptr)
{
  if (!runner_ptr) return;
  std::lock_guard<std::mutex> lock(g_sqlite_mutex);
  auto it = g_runner_connections.find(runner_ptr);
  if (it != g_runner_connections.end()) {
    for (int handle : it->second) {
      g_connections.erase(handle);
    }
    g_runner_connections.erase(it);
  }
}

std::string SqliteHostApi::GetLastResultCsv()
{
  std::lock_guard<std::mutex> lock(g_sqlite_mutex);
  return g_last_query_csv;
}

std::string SqliteHostApi::GetLastResultJson()
{
  std::lock_guard<std::mutex> lock(g_sqlite_mutex);
  return g_last_query_json;
}

std::string SqliteHostApi::CsvToJson(std::string_view csv)
{
  // Whole rows: a line ending inside quotes continues on the next.
  std::vector<std::string_view> rows;
  size_t start = 0, at = 0;
  bool in_quote = false;
  while (at <= csv.size()) {
    size_t end = csv.find('\n', at);
    if (end == std::string_view::npos) end = csv.size();
    std::string_view line = csv.substr(at, end - at);
    in_quote = CsvScanLine(line, ',', in_quote).in_quote;
    if (!in_quote) {
      std::string_view row = csv.substr(start, end - start);
      if (!row.empty() && row.back() == '\r') row.remove_suffix(1);
      if (!row.empty()) rows.push_back(row);
      start = end + 1;
    }
    at = end + 1;
  }
  if (rows.empty()) return "";

  std::vector<std::string> names;
  for (CsvCell &cell : CsvParseRow(rows[0], ',').cells) names.push_back(std::move(cell.value));
  std::string json = "[";
  for (size_t r = 1; r < rows.size(); r++) {
    json += r > 1 ? ",\n  {" : "\n  {";
    CsvRow row = CsvParseRow(rows[r], ',');
    for (size_t c = 0; c < names.size(); c++) {
      if (c > 0) json += ", ";
      json += "\"" + EscapeJson(names[c]) + "\": \"";
      json += c < row.cells.size() ? EscapeJson(row.cells[c].value) : "";
      json += "\"";
    }
    json += "}";
  }
  json += rows.size() > 1 ? "\n]\n" : "]\n";
  return json;
}

std::vector<std::string> SqliteHostApi::GetAllOpenTables()
{
  std::lock_guard<std::mutex> lock(g_sqlite_mutex);
  std::vector<std::string> all_tables;
  std::unordered_set<std::string> seen;
  for (const auto &[h, conn] : g_connections) {
    if (!conn || !conn->is_open || !conn->db) continue;
    SqliteStmtOwned stmt;
    const char *q = "SELECT name FROM sqlite_schema WHERE type IN ('table', 'view') AND name NOT LIKE 'sqlite_%' ORDER BY name;";
    if (sqlite3_prepare_v2(conn->db, q, -1, stmt.Out(), nullptr) == SQLITE_OK) {
      while (sqlite3_step(stmt) == SQLITE_ROW) {
        const unsigned char *name = sqlite3_column_text(stmt, 0);
        if (name && seen.insert((const char *)name).second) {
          all_tables.push_back((const char *)name);
        }
      }
    }
  }
  return all_tables;
}

std::vector<std::string> SqliteHostApi::GetAllOpenColumns()
{
  std::lock_guard<std::mutex> lock(g_sqlite_mutex);
  std::vector<std::string> all_cols;
  std::unordered_set<std::string> seen;
  for (const auto &[h, conn] : g_connections) {
    if (!conn || !conn->is_open || !conn->db) continue;
    std::vector<std::string> tables;
    SqliteStmtOwned tstmt;
    const char *tq = "SELECT name FROM sqlite_schema WHERE type IN ('table', 'view') AND name NOT LIKE 'sqlite_%';";
    if (sqlite3_prepare_v2(conn->db, tq, -1, tstmt.Out(), nullptr) == SQLITE_OK) {
      while (sqlite3_step(tstmt) == SQLITE_ROW) {
        const unsigned char *name = sqlite3_column_text(tstmt, 0);
        if (name) tables.push_back((const char *)name);
      }
    }
    for (const auto &tbl : tables) {
      std::string pragma = "PRAGMA table_info(\"" + tbl + "\");";
      SqliteStmtOwned cstmt;
      if (sqlite3_prepare_v2(conn->db, pragma.c_str(), -1, cstmt.Out(), nullptr) == SQLITE_OK) {
        while (sqlite3_step(cstmt) == SQLITE_ROW) {
          const unsigned char *cname = sqlite3_column_text(cstmt, 1);
          if (cname && seen.insert((const char *)cname).second) {
            all_cols.push_back((const char *)cname);
          }
        }
      }
    }
  }
  return all_cols;
}
