#pragma once
#include <string>
#include <vector>

struct Redactor;
struct UiBuilder;
struct ResourcePack;

struct SqliteColumn {
  std::string name;
  std::string type;
  bool is_pk = false;
  bool not_null = false;
  std::string default_val;
};

struct SqliteTable {
  std::string name;
  bool is_view = false;
  int row_count = -1;
  bool expanded = false;
  std::vector<SqliteColumn> columns;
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

  ~SqliteView();
  void Draw(Redactor &redactor, UiBuilder &ui, ResourcePack &res);
  void Connect(const std::string &path);
  void Disconnect();
  void LoadTables();
  void ExecuteQuery(Redactor &redactor, const std::string &query);
  
  // Table Quick Actions
  void InsertTemplateForTable(Redactor &redactor, const SqliteTable &table);
  void CountRowsForTable(SqliteTable &table);

  // Result Export
  bool ExportLastResultToCsv(const std::string &filepath);
  bool ExportLastResultToJson(const std::string &filepath);

  // Reusing Redactor Text Engine for SQL
  void OpenNewQueryTab(Redactor &redactor, const std::string &initial_sql = "");
  void ExecuteActiveEditorQuery(Redactor &redactor);
  bool IsConnected() const { return db != nullptr; }

  std::vector<std::string> GetTableNames() const {
    std::vector<std::string> names;
    names.reserve(tables.size());
    for (const auto &t : tables) names.push_back(t.name);
    return names;
  }
};
