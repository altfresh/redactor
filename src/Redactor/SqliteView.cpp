#include "SqliteView.hpp"
#include "Redactor.hpp"
#include "UI/Builder.hpp"
#include "Button.hpp"
#include "sqlite3.h"
#include <chrono>
#include <cctype>
#include <algorithm>

static std::string ToLowerStr(std::string_view s) {
  std::string res(s);
  for (char &c : res) c = (char)std::tolower((unsigned char)c);
  return res;
}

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
  status_msg = "✓ Connected: " + std::to_string(tables.size()) + " tables/views found";
}

void SqliteView::Disconnect() {
  if (db) {
    sqlite3_close((sqlite3*)db);
    db = nullptr;
  }
  tables.clear();
  error_msg.clear();
  status_msg.clear();
}

void SqliteView::LoadTables() {
  tables.clear();
  if (!db) return;
  
  const char *sql = "SELECT type, name FROM sqlite_master WHERE type IN ('table', 'view') AND name NOT LIKE 'sqlite_%' ORDER BY type, name;";
  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2((sqlite3*)db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
    while (sqlite3_step(stmt) == SQLITE_ROW) {
      const unsigned char *type_txt = sqlite3_column_text(stmt, 0);
      const unsigned char *name_txt = sqlite3_column_text(stmt, 1);
      if (name_txt) {
        SqliteTable tbl;
        tbl.name = (const char*)name_txt;
        tbl.is_view = (type_txt && std::string((const char*)type_txt) == "view");
        tables.push_back(std::move(tbl));
      }
    }
    sqlite3_finalize(stmt);
  } else {
    error_msg = sqlite3_errmsg((sqlite3*)db);
    return;
  }

  // Load row counts and column schemas
  for (auto &table : tables) {
    // 1. Row count (for tables)
    if (!table.is_view) {
      std::string count_sql = "SELECT COUNT(*) FROM \"" + table.name + "\";";
      sqlite3_stmt *cnt_stmt = nullptr;
      if (sqlite3_prepare_v2((sqlite3*)db, count_sql.c_str(), -1, &cnt_stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(cnt_stmt) == SQLITE_ROW) {
          table.row_count = sqlite3_column_int(cnt_stmt, 0);
        }
        sqlite3_finalize(cnt_stmt);
      }
    }

    // 2. Column schema via PRAGMA table_info
    std::string pragma_sql = "PRAGMA table_info(\"" + table.name + "\");";
    sqlite3_stmt *p_stmt = nullptr;
    if (sqlite3_prepare_v2((sqlite3*)db, pragma_sql.c_str(), -1, &p_stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(p_stmt) == SQLITE_ROW) {
        SqliteColumn col;
        const unsigned char *cname = sqlite3_column_text(p_stmt, 1);
        const unsigned char *ctype = sqlite3_column_text(p_stmt, 2);
        int notnull = sqlite3_column_int(p_stmt, 3);
        const unsigned char *dflt = sqlite3_column_text(p_stmt, 4);
        int pk = sqlite3_column_int(p_stmt, 5);

        if (cname) col.name = (const char*)cname;
        if (ctype) col.type = (const char*)ctype;
        col.not_null = (notnull != 0);
        col.is_pk = (pk > 0);
        if (dflt) col.default_val = (const char*)dflt;

        table.columns.push_back(std::move(col));
      }
      sqlite3_finalize(p_stmt);
    }
  }
}

void SqliteView::OpenNewQueryTab(Redactor &redactor, const std::string &initial_sql) {
  auto names = GetTableNames();
  std::string default_table = !names.empty() ? names[0] : "sqlite_master";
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

void SqliteView::InsertTemplateForTable(Redactor &redactor, const SqliteTable &table) {
  std::string cols;
  std::string vals;
  for (const auto &c : table.columns) {
    if (c.is_pk && c.type.find("INT") != std::string::npos) {
      continue; // Skip autoincrement integer PK
    }
    if (!cols.empty()) {
      cols += ", ";
      vals += ", ";
    }
    cols += "\"" + c.name + "\"";
    if (c.type.find("INT") != std::string::npos || c.type.find("REAL") != std::string::npos || c.type.find("NUM") != std::string::npos || c.type.find("FLOA") != std::string::npos || c.type.find("DOUB") != std::string::npos) {
      vals += "0";
    } else {
      vals += "'value'";
    }
  }

  std::string sql = "INSERT INTO \"" + table.name + "\" (" + cols + ")\nVALUES (" + vals + ");\n";

  Editor *editor = redactor.GetEditor();
  if (editor && editor->file_target.filename == "query.sql") {
    editor->buffer.Insert(editor->buffer.GetEndCursor(), "\n" + sql);
    editor->cursor_a = editor->buffer.GetEndCursor();
    editor->cursor_b = editor->cursor_a;
    editor->CenterScrollToCursor();
    editor->Focus();
  } else {
    OpenNewQueryTab(redactor, "-- Insert Template for " + table.name + "\n" + sql);
  }
}

void SqliteView::CountRowsForTable(SqliteTable &table) {
  if (!db) return;
  std::string sql = "SELECT COUNT(*) FROM \"" + table.name + "\";";
  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2((sqlite3*)db, sql.c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
    if (sqlite3_step(stmt) == SQLITE_ROW) {
      table.row_count = sqlite3_column_int(stmt, 0);
      status_msg = "✓ Table \"" + table.name + "\" has " + std::to_string(table.row_count) + " rows";
    }
    sqlite3_finalize(stmt);
  } else {
    error_msg = sqlite3_errmsg((sqlite3*)db);
  }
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
  
  // Database Path Input Row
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
      table_filter_focused = false;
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

  // Connect & Browse Buttons
  ui.BeginRow();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    if (Button(ui, "Connect")) {
      Connect(db_path);
    }
    ui.InsertGap(6, 0);
    if (Button(ui, "Browse...")) {
      redactor.OpenFileDialog();
    }
    if (db) {
      ui.InsertGap(6, 0);
      if (Button(ui, "Disconnect")) {
        Disconnect();
      }
    }
  ui.End();
  
  // Error Banner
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

  // Status Banner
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
    ui.InsertGap(0, 6);

    // New SQL Query Button
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      if (Button(ui, "+ New SQL Query (Editor)")) {
        OpenNewQueryTab(redactor);
      }
    ui.End();
    ui.InsertGap(0, 8);

    // Filter tables input
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      ui.SetID("table_filter_input");
      ui.SetColor(table_filter_focused ? 0x444444FF : 0x2A2A2AFF);
      ui.SetBorder(table_filter_focused ? 0x6688CCFF : 0x444444FF);
      if (ui.IsHovered()) ui.SetColor(0x353535FF);
      if (ui.IsClicked()) {
        table_filter_focused = true;
        db_path_focused = false;
        query_focused = false;
      }
      ui.SetPadding(6, 4);
      if (table_filter.empty() && !table_filter_focused) {
        ui.MediaText("font.ui", "Filter tables & views...", 0x888888FF);
      } else {
        std::string filter_display = table_filter + (table_filter_focused ? "|" : "");
        ui.MediaText("font.ui", filter_display.c_str(), 0xFFFFFFFF);
      }
      if (!table_filter.empty()) {
        ui.Spring(1);
        if (Button(ui, "x")) {
          table_filter.clear();
        }
      }
    ui.End();
    ui.InsertGap(0, 6);

    // Section Header
    ui.BeginRow();
      std::string tbl_hdr = "Objects (" + std::to_string(tables.size()) + "):";
      ui.MediaText("font.ui", tbl_hdr.c_str(), 0xAAAAAAFF);
      ui.Spring(1);
      if (Button(ui, "Refresh")) {
        LoadTables();
      }
    ui.End();
    ui.InsertGap(0, 4);

    // Scrollable Table & Column Tree Container
    std::string lower_filter = ToLowerStr(table_filter);

    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      ui.SetID("SqliteTableTree");
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      ui.SetInteractive(false);

      for (size_t t_idx = 0; t_idx < tables.size(); t_idx++) {
        auto &table = tables[t_idx];
        if (!lower_filter.empty() && ToLowerStr(table.name).find(lower_filter) == std::string::npos) {
          continue;
        }

        // Table Header Row
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.SetPadding(2, 2);
          ui.SetPointerCursor();
          if (ui.IsHovered()) ui.SetColor(0x2E3440FF);

          // Chevron expand/collapse button
          std::string chev_id = "chev_" + table.name;
          std::string chev_text = table.expanded ? "v " : "> ";
          ui.SetID(chev_id.c_str());
          if (ui.IsClicked()) {
            table.expanded = !table.expanded;
          }
          ui.MediaText("font.ui", chev_text.c_str(), 0x888888FF);

          // Table / View Badge
          if (table.is_view) {
            ui.MediaText("font.ui", "[VIEW] ", 0xBB9AF7FF);
          } else {
            ui.MediaText("font.ui", "[TBL] ", 0x7AA2F7FF);
          }

          // Table Name Button (clicks to query top 1000)
          std::string tbl_btn_id = "tbl_" + table.name;
          if (Button(ui, tbl_btn_id.c_str())) {
            ExecuteQuery(redactor, "SELECT * FROM \"" + table.name + "\" LIMIT 1000;");
          }
          ui.MediaText("font.ui", table.name.c_str(), 0xEEEEEEFF);

          // Row Count Tag
          if (table.row_count >= 0) {
            std::string cnt_str = " (" + std::to_string(table.row_count) + ")";
            ui.MediaText("font.ui", cnt_str.c_str(), 0x888888FF);
          }
        ui.End();

        // Columns List (when expanded)
        if (table.expanded) {
          // Table Quick Actions Bar
          ui.BeginRow();
            ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
            ui.SetPadding(2, 2);
            ui.InsertGap(18, 0);

            if (Button(ui, ("sel_" + table.name).c_str())) {
              ExecuteQuery(redactor, "SELECT * FROM \"" + table.name + "\" LIMIT 100;");
            }
            ui.MediaText("font.ui", "Select 100", 0x7AA2F7FF);
            ui.InsertGap(6, 0);

            if (Button(ui, ("sch_" + table.name).c_str())) {
              ExecuteQuery(redactor, "PRAGMA table_info(\"" + table.name + "\");");
            }
            ui.MediaText("font.ui", "Schema", 0xE0AF68FF);
            ui.InsertGap(6, 0);

            if (!table.is_view) {
              if (Button(ui, ("ins_" + table.name).c_str())) {
                InsertTemplateForTable(redactor, table);
              }
              ui.MediaText("font.ui", "Insert", 0x9ECE6AFF);
              ui.InsertGap(6, 0);
            }

            if (Button(ui, ("cnt_" + table.name).c_str())) {
              CountRowsForTable(table);
            }
            ui.MediaText("font.ui", "Count", 0xBB9AF7FF);
          ui.End();

          ui.InsertGap(0, 4);

          for (const auto &col : table.columns) {
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              ui.SetPadding(2, 1);
              ui.InsertGap(20, 0); // Indent for column
              
              // Column name
              ui.MediaText("font.ui", col.name.c_str(), 0xDDDDDDFF);
              ui.InsertGap(6, 0);
              
              // Column type
              ui.MediaText("font.ui", col.type.c_str(), 0x7DCFFFFF);
              
              // PK badge
              if (col.is_pk) {
                ui.InsertGap(4, 0);
                ui.MediaText("font.ui", "[PK]", 0xE0AF68FF);
              }
              
              // Not Null badge
              if (col.not_null) {
                ui.InsertGap(4, 0);
                ui.MediaText("font.ui", "[NN]", 0x7AA2F7FF);
              }

              // Default value
              if (!col.default_val.empty()) {
                ui.InsertGap(4, 0);
                std::string def_text = "=" + col.default_val;
                ui.MediaText("font.ui", def_text.c_str(), 0x666666FF);
              }
            ui.End();
          }
        }
        ui.InsertGap(0, 2);
      }
    ui.End();
  }
  
  ui.End();
}
