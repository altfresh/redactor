#pragma once
#include <string>
#include <vector>
#include <cstdint>

struct Redactor;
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

struct SqliteView {
  std::string db_path = "";
  void *db = nullptr;
  
  std::vector<SqliteTable> tables;
  std::string error_msg;
  std::string status_msg;
  
  std::string query = "";
  std::string table_filter = "";
  
  bool db_path_focused = false;
  bool query_focused = false;
  bool table_filter_focused = false;
  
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
  void Draw(Redactor &redactor, UiBuilder &ui, ResourcePack &res);
  void Draw(RedactorWindow &window, UiBuilder &ui, ResourcePack &res);
  void Connect(const std::string &path);
  void Disconnect();
  void LoadTables();
  void ExecuteQuery(Redactor &redactor, const std::string &query);

  // Temporary: RedactorWindow overload during transition
  void ExecuteQuery(RedactorWindow &window, const std::string &query);

  // Table Quick Actions
  void InsertTemplateForTable(Redactor &redactor, const SqliteTable &table);
  void CountRowsForTable(SqliteTable &table);
  void CopyTableDdl(Redactor &redactor, const SqliteTable &table);
  void ExportTableData(Redactor &redactor, const SqliteTable &table, bool is_json);

  // Result Export
  bool ExportLastResultToCsv(const std::string &filepath);
  bool ExportLastResultToJson(const std::string &filepath);

  // Reusing Redactor Text Engine for SQL
  void OpenNewQueryTab(Redactor &redactor, const std::string &initial_sql = "");  // Old version (deprecated)
  void OpenNewQueryTab(RedactorWindow &window, const std::string &initial_sql = "");
  void ExecuteActiveEditorQuery(Redactor &redactor);  // Old version (deprecated)
  void ExecuteActiveEditorQuery(RedactorWindow &window);
  bool IsConnected() const { return db != nullptr; }

  void RefreshDiscoveredDatabases(Redactor &redactor);

  std::vector<std::string> GetTableNames() const {
    std::vector<std::string> names;
    names.reserve(tables.size());
    for (const auto &t : tables) names.push_back(t.name);
    return names;
  }

  std::vector<std::string> GetAllColumnNames() const {
    std::vector<std::string> cols;
    for (const auto &t : tables) {
      for (const auto &c : t.columns) {
        cols.push_back(c.name);
      }
    }
    return cols;
  }
};

