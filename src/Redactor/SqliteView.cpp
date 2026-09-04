#include "SqliteView.hpp"
#include "Redactor.hpp"
#include "UI/Builder.hpp"
#include "Button.hpp"
#include "sqlite3.h"
#include <chrono>
#include <cctype>
#include <algorithm>

SqliteView::~SqliteView() {
  Disconnect();
}

void SqliteView::Connect(const std::string &path) {
  Disconnect();
  error_msg.clear();
  status_msg.clear();
  
  if (path.empty()) {
    error_msg = "Database path cannot be empty.";
    return;
  }

  if (sqlite3_open(path.c_str(), (sqlite3**)&db) != SQLITE_OK) {
    error_msg = sqlite3_errmsg((sqlite3*)db);
    Disconnect();
    return;
  }
  
  db_path = path;
  LoadTables();
  status_msg = "✓ Connected to " + path;
}

void SqliteView::Disconnect() {
  if (db) {
    sqlite3_close((sqlite3*)db);
    db = nullptr;
  }
  tables.clear();
}

void SqliteView::LoadTables() {
  tables.clear();
  if (!db) return;
  
  const char *sql = "SELECT name FROM sqlite_master WHERE type IN ('table', 'view') AND name NOT LIKE 'sqlite_%' ORDER BY name;";
  sqlite3_stmt *stmt;
  if (sqlite3_prepare_v2((sqlite3*)db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
    while (sqlite3_step(stmt) == SQLITE_ROW) {
      const unsigned char *name = sqlite3_column_text(stmt, 0);
      if (name) {
        tables.push_back((const char *)name);
      }
    }
    sqlite3_finalize(stmt);
  } else {
    error_msg = sqlite3_errmsg((sqlite3*)db);
  }
}

void SqliteView::OpenNewQueryTab(Redactor &redactor, const std::string &initial_sql) {
  std::string default_table = !tables.empty() ? tables[0] : "sqlite_master";
  std::string sql = !initial_sql.empty() ? initial_sql :
    "-- SQLite Query Scratchpad\n"
    "-- Write SQL queries and press Ctrl+Enter to execute\n\n"
    "SELECT * FROM " + default_table + " LIMIT 100;\n";

  auto editor = std::make_unique<Editor>(*redactor.lsp_service, redactor.hl, redactor.res.pack, redactor.ext_registry, "query.sql", sql);
  editor->file_target.filename = "query.sql";
  editor->file_target.is_file = true;
  editor->Focus();
  redactor.editor_controller.editors.push_back(std::move(editor));
  redactor.editor_controller.selected_editor = redactor.editor_controller.editors.size() - 1;
}

void SqliteView::ExecuteActiveEditorQuery(Redactor &redactor) {
  if (!db) {
    redactor.layout.show_sidebar = true;
    redactor.sidebar_view = SidebarViewKind::SQLITE;
    error_msg = "No SQLite database connected. Connect or open a database first.";
    return;
  }

  Editor *editor = redactor.GetEditor();
  std::string sql_to_run;

  if (editor) {
    if (editor->cursor_a != editor->cursor_b) {
      BufferRange r = { editor->cursor_b, editor->cursor_a };
      if (r.from > r.to) std::swap(r.from, r.to);
      sql_to_run = editor->buffer.GetRange(r);
    } else {
      sql_to_run = editor->buffer.GetRange(editor->buffer.GetWholeRange());
    }
  }

  // Trim whitespace
  size_t first = sql_to_run.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) {
    if (!query.empty()) {
      sql_to_run = query;
    } else {
      error_msg = "No SQL query to execute. Type a query or select text.";
      return;
    }
  }

  ExecuteQuery(redactor, sql_to_run);
}

void SqliteView::ExecuteQuery(Redactor &redactor, const std::string &query_text) {
  if (!db) {
    error_msg = "No database connected.";
    return;
  }
  error_msg.clear();
  status_msg.clear();

  auto start_time = std::chrono::steady_clock::now();
  
  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2((sqlite3*)db, query_text.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    error_msg = sqlite3_errmsg((sqlite3*)db);
    return;
  }
  
  int cols = sqlite3_column_count(stmt);

  // If cols == 0, this is DDL or DML (INSERT, UPDATE, DELETE, CREATE, DROP, ALTER, PRAGMA)
  if (cols == 0) {
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE && rc != SQLITE_ROW && rc != SQLITE_OK) {
      error_msg = sqlite3_errmsg((sqlite3*)db);
      return;
    }

    int changes = sqlite3_changes((sqlite3*)db);
    auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start_time).count();
    double ms = (double)elapsed / 1000.0;
    char time_str[32];
    snprintf(time_str, sizeof(time_str), "%.1f", ms);

    status_msg = "✓ Statement executed (" + std::to_string(changes) + " rows affected in " + time_str + " ms)";
    LoadTables(); // Reload tables list in case DDL created or dropped objects
    return;
  }
  
  // cols > 0: Result set (SELECT, PRAGMA returning rows)
  std::string csv = "";
  for (int i = 0; i < cols; i++) {
    csv += sqlite3_column_name(stmt, i);
    if (i < cols - 1) csv += ",";
  }
  csv += "\n";
  
  int row_count = 0;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    row_count++;
    for (int i = 0; i < cols; i++) {
      const unsigned char *text = sqlite3_column_text(stmt, i);
      std::string val = text ? (const char*)text : "";
      
      bool needs_quotes = val.find(',') != std::string::npos || val.find('\n') != std::string::npos || val.find('"') != std::string::npos;
      if (needs_quotes) {
        size_t pos = 0;
        while ((pos = val.find('"', pos)) != std::string::npos) {
          val.replace(pos, 1, "\"\"");
          pos += 2;
        }
        csv += "\"" + val + "\"";
      } else {
        csv += val;
      }
      
      if (i < cols - 1) csv += ",";
    }
    csv += "\n";
  }
  sqlite3_finalize(stmt);

  auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start_time).count();
  double ms = (double)elapsed / 1000.0;
  char time_str[32];
  snprintf(time_str, sizeof(time_str), "%.1f", ms);

  status_msg = "✓ " + std::to_string(row_count) + " rows returned in " + time_str + " ms";

  // Derive tab title from query
  std::string tab_title = "[SQL Result]";
  std::string upper_q = query_text;
  for (char &c : upper_q) c = (char)std::toupper((unsigned char)c);
  size_t from_pos = upper_q.find("FROM ");
  if (from_pos != std::string::npos) {
    size_t name_start = upper_q.find_first_not_of(" \t`\"[", from_pos + 5);
    if (name_start != std::string::npos) {
      size_t name_end = upper_q.find_first_of(" \t\r\n;`\"]", name_start);
      std::string tbl = query_text.substr(name_start, (name_end != std::string::npos) ? (name_end - name_start) : std::string::npos);
      if (!tbl.empty() && tbl.size() < 24) {
        tab_title = "[SQL] " + tbl;
      }
    }
  }
  
  auto editor = std::make_unique<Editor>(*redactor.lsp_service, redactor.hl, redactor.res.pack, redactor.ext_registry, tab_title, csv);
  editor->ToggleTableView(redactor.res.pack);
  editor->Focus();
  redactor.editor_controller.editors.push_back(std::move(editor));
  redactor.editor_controller.selected_editor = redactor.editor_controller.editors.size() - 1;
}

void SqliteView::Draw(Redactor &redactor, UiBuilder &ui, ResourcePack &res) {
  ui.SetPadding(10, 10);
  ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
  ui.BeginColumn();
  
  ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetID("db_path_input");
    ui.SetColor(db_path_focused ? 0x555555FF : 0x3A3A3AFF);
    ui.SetBorder(db_path_focused ? 0x6688CCFF : 0x444444FF);
    if (ui.IsHovered()) ui.SetColor(0x4A4A4AFF);
    if (ui.IsClicked()) {
      db_path_focused = true;
      query_focused = false;
    }
    ui.SetPadding(8, 4);
    if (db_path.empty() && !db_path_focused) {
      ui.MediaText("font.ui", "Enter DB path...", 0x888888FF);
    } else {
      std::string display_text = db_path + (db_path_focused ? "|" : "");
      ui.MediaText("font.ui", display_text.c_str(), 0xFFFFFFFF);
    }
  ui.End();
  
  ui.InsertGap(0, 4);

  ui.BeginRow();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    if (Button(ui, "Connect")) {
      Connect(db_path);
    }
    ui.InsertGap(6, 0);
    if (Button(ui, "Browse...")) {
      redactor.OpenFileDialog();
    }
  ui.End();
  
  if (!error_msg.empty()) {
    ui.InsertGap(0, 6);
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(8, 6);
      ui.SetColor(0x441111FF);  // Soft dark red error banner background
      ui.SetBorder(0x883333FF); // Muted red border
      ui.MediaText("font.ui", error_msg.c_str(), 0xFF8888FF); // Soft red text
    ui.End();
    ui.InsertGap(0, 4);
  }

  if (!status_msg.empty()) {
    ui.InsertGap(0, 6);
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetPadding(8, 6);
      ui.SetColor(0x1B382BFF);  // Soft dark green status background
      ui.SetBorder(0x2E6F40FF); // Soft green border
      ui.MediaText("font.ui", status_msg.c_str(), 0x73D216FF); // Soft green text
    ui.End();
    ui.InsertGap(0, 4);
  }
  
  if (db) {
    ui.InsertGap(0, 4);
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      if (Button(ui, "+ New SQL Query (Editor)")) {
        OpenNewQueryTab(redactor);
      }
    ui.End();
    ui.InsertGap(0, 6);

    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.BeginColumn();
      ui.MediaText("font.ui", "Tables:", 0xFFFFFFFF);
      for (const auto &table : tables) {
        if (Button(ui, table.c_str())) {
          ExecuteQuery(redactor, "SELECT * FROM " + table + " LIMIT 1000;");
        }
      }
      
      ui.InsertGap(0, 8);
      ui.MediaText("font.ui", "SQL Query:", 0xCCCCCCFF);
      ui.InsertGap(0, 4);
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1.0f), ui.DimPx(80));
        ui.SetID("query_input");
        ui.SetColor(query_focused ? 0x2A2A2AFF : 0x222222FF);
        ui.SetBorder(query_focused ? 0x6688CCFF : 0x444444FF);
        if (ui.IsHovered()) ui.SetColor(0x333333FF);
        if (ui.IsClicked()) {
          query_focused = true;
          db_path_focused = false;
        }
        ui.SetPadding(8, 8);
        if (query.empty() && !query_focused) {
          ui.MediaText("font.ui", "Enter SQL query...", 0x888888FF);
        } else {
          std::string display_text = query + (query_focused ? "|" : "");
          ui.MediaText("font.ui", display_text.c_str(), 0xFFFFFFFF);
        }
      ui.End();
      ui.InsertGap(0, 6);
      
      if (Button(ui, "Execute Query")) {
        ExecuteQuery(redactor, query);
      }
    ui.End();
  }
  
  ui.End();
}
