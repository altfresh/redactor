#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include "UI/TextInput.hpp"
#include "Ext/SqlExtension.hpp"

struct RedactorWindow;
struct UiBuilder;
struct ResourcePack;

struct SqliteForeignKey {
  std::string from_col;
  std::string to_table;
  std::string to_col;
};

struct SqliteIndex {
  std::string name;
  bool is_unique = false;
  std::vector<std::string> columns;
};

struct SqliteColumn {
  std::string name;
  std::string type;
  bool is_pk = false;
  bool not_null = false;
  std::string default_val;
  std::string fk_target; // e.g. "users(id)"
};

struct SqliteTable {
  std::string name;
  bool is_view = false;
  int row_count = -1;
  bool expanded = false;
  bool indexes_expanded = false;
  std::string ddl_sql;
  std::vector<SqliteColumn> columns;
  std::vector<SqliteIndex> indexes;
  std::vector<SqliteForeignKey> foreign_keys;
};

struct SqliteHistoryEntry {
  std::string sql;
  std::string timestamp;
  double duration_ms = 0.0;
  int rows = 0;
  bool success = true;
};

/**
 * @deprecated SqliteView is deprecated in favor of the Umka-based SQLite extension
 * in extensions/sqlite/. Core CLI flags (--sqlite), file associations (.db, .sqlite, .sqlite3),
 * and workbench commands now route through OpenSqliteDatabase() and the extension host.
 * Native SqliteView is maintained as a backward-compatibility fallback during the deprecation
 * transition phase and will be removed once extension coverage is fully consolidated.
 */
struct SqliteView : ISqlSchemaProvider {
  TextInput path_input;
  void *db = nullptr;

  std::vector<SqliteTable> tables;
  std::string error_msg;
  std::string status_msg;

  TextInput table_filter_input;

  // Tab Management & Result Export
  bool reuse_result_tab = true;
  std::string last_result_csv;
  std::string last_result_json;
  std::string last_result_table;

  // Query History
  std::vector<SqliteHistoryEntry> query_history;
  bool history_expanded = false;

  // Workspace Discovery & Recents
  std::vector<std::string> recent_dbs;
  std::vector<std::string> discovered_dbs;
  uint64_t last_discovery_time = 0;

  ~SqliteView();
  void Draw(RedactorWindow &window, UiBuilder &ui, ResourcePack &res);
  void Connect(const std::string &path);
  void Disconnect();
  void LoadTables();
  void ExecuteQuery(RedactorWindow &window, const std::string &query);

  // Table Quick Actions
  void InsertTemplateForTable(RedactorWindow &window, const SqliteTable &table);
  void CountRowsForTable(SqliteTable &table);
  void CopyTableDdl(RedactorWindow &window, const SqliteTable &table);
  void ExportTableData(RedactorWindow &window, const SqliteTable &table, bool is_json);

  // Result Export
  bool ExportLastResultToCsv(const std::string &filepath);
  bool ExportLastResultToJson(const std::string &filepath);

  // SQL Query Tabs
  void OpenNewQueryTab(RedactorWindow &window, const std::string &initial_sql = "");
  void ExecuteActiveEditorQuery(RedactorWindow &window);
  bool IsConnected() const override { return db != nullptr; }

  void RefreshDiscoveredDatabases(RedactorWindow &window);

  std::vector<std::string> GetTableNames() const override {
    std::vector<std::string> names;
    names.reserve(tables.size());
    for (const auto &t : tables) names.push_back(t.name);
    return names;
  }

  std::vector<std::string> GetAllColumnNames() const override {
    std::vector<std::string> cols;
    for (const auto &t : tables) {
      for (const auto &c : t.columns) {
        cols.push_back(c.name);
      }
    }
    return cols;
  }
};
