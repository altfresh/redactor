#pragma once
#include <string>
#include <vector>

struct Redactor;
struct UiBuilder;
struct ResourcePack;

struct SqliteView {
  std::string db_path = "";
  void *db = nullptr;
  
  std::vector<std::string> tables;
  std::string error_msg;
  std::string status_msg;
  
  std::string query = "";
  
  bool db_path_focused = false;
  bool query_focused = false;
  
  ~SqliteView();
  void Draw(Redactor &redactor, UiBuilder &ui, ResourcePack &res);
  void Connect(const std::string &path);
  void Disconnect();
  void LoadTables();
  void ExecuteQuery(Redactor &redactor, const std::string &query);
  
  // Reusing Redactor Text Engine for SQL
  void OpenNewQueryTab(Redactor &redactor, const std::string &initial_sql = "");
  void ExecuteActiveEditorQuery(Redactor &redactor);
  bool IsConnected() const { return db != nullptr; }
};
