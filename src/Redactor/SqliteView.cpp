#include "SqliteView.hpp"
#include "Redactor.hpp"
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "UI/Builder.hpp"
#include "Button.hpp"
#include "sqlite3.h"
#include <chrono>
#include <cctype>
#include <algorithm>
#include <fstream>
#include <SDL3/SDL_clipboard.h>
#include <SDL3/SDL_timer.h>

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

  // Add to recent databases
  auto it = std::find(recent_dbs.begin(), recent_dbs.end(), path);
  if (it != recent_dbs.end()) {
    recent_dbs.erase(it);
  }
  recent_dbs.insert(recent_dbs.begin(), path);
  if (recent_dbs.size() > 5) {
    recent_dbs.pop_back();
  }

  LoadTables();
  status_msg = "✓ Connected: " + std::to_string(tables.size()) + " tables/views found";
}

void SqliteView::Disconnect() {
  if (db) {
    sqlite3_close((sqlite3*)db);
    db = nullptr;
  }
  tables.clear();
  last_result_csv.clear();
  last_result_json.clear();
  last_result_table.clear();
  error_msg.clear();
  status_msg.clear();
}

void SqliteView::LoadTables() {
  tables.clear();
  if (!db) return;
  
  const char *sql = "SELECT type, name, sql FROM sqlite_master WHERE type IN ('table', 'view') AND name NOT LIKE 'sqlite_%' ORDER BY type, name;";
  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2((sqlite3*)db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
    while (sqlite3_step(stmt) == SQLITE_ROW) {
      const unsigned char *type_txt = sqlite3_column_text(stmt, 0);
      const unsigned char *name_txt = sqlite3_column_text(stmt, 1);
      const unsigned char *sql_txt  = sqlite3_column_text(stmt, 2);
      if (name_txt) {
        SqliteTable tbl;
        tbl.name = (const char*)name_txt;
        tbl.is_view = (type_txt && std::string((const char*)type_txt) == "view");
        if (sql_txt) tbl.ddl_sql = (const char*)sql_txt;
        tables.push_back(std::move(tbl));
      }
    }
    sqlite3_finalize(stmt);
  } else {
    error_msg = sqlite3_errmsg((sqlite3*)db);
    return;
  }

  // Load row counts, column schemas, foreign keys, and indexes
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

    // 3. Foreign Keys via PRAGMA foreign_key_list
    std::string fk_sql = "PRAGMA foreign_key_list(\"" + table.name + "\");";
    sqlite3_stmt *fk_stmt = nullptr;
    if (sqlite3_prepare_v2((sqlite3*)db, fk_sql.c_str(), -1, &fk_stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(fk_stmt) == SQLITE_ROW) {
        const unsigned char *to_tbl = sqlite3_column_text(fk_stmt, 2);
        const unsigned char *from_c = sqlite3_column_text(fk_stmt, 3);
        const unsigned char *to_c   = sqlite3_column_text(fk_stmt, 4);
        if (from_c && to_tbl) {
          SqliteForeignKey fk;
          fk.from_col = (const char*)from_c;
          fk.to_table = (const char*)to_tbl;
          fk.to_col   = to_c ? (const char*)to_c : "";
          table.foreign_keys.push_back(fk);
          for (auto &c : table.columns) {
            if (c.name == fk.from_col) {
              c.fk_target = fk.to_table + (fk.to_col.empty() ? "" : ("(" + fk.to_col + ")"));
              break;
            }
          }
        }
      }
      sqlite3_finalize(fk_stmt);
    }

    // 4. Indexes via PRAGMA index_list
    std::string idx_sql = "PRAGMA index_list(\"" + table.name + "\");";
    sqlite3_stmt *idx_stmt = nullptr;
    if (sqlite3_prepare_v2((sqlite3*)db, idx_sql.c_str(), -1, &idx_stmt, nullptr) == SQLITE_OK) {
      while (sqlite3_step(idx_stmt) == SQLITE_ROW) {
        const unsigned char *iname = sqlite3_column_text(idx_stmt, 1);
        int uniq = sqlite3_column_int(idx_stmt, 2);
        if (iname) {
          SqliteIndex index;
          index.name = (const char*)iname;
          index.is_unique = (uniq != 0);

          // Get columns in this index via PRAGMA index_info
          std::string info_sql = "PRAGMA index_info(\"" + index.name + "\");";
          sqlite3_stmt *info_stmt = nullptr;
          if (sqlite3_prepare_v2((sqlite3*)db, info_sql.c_str(), -1, &info_stmt, nullptr) == SQLITE_OK) {
            while (sqlite3_step(info_stmt) == SQLITE_ROW) {
              const unsigned char *col_name = sqlite3_column_text(info_stmt, 2);
              if (col_name) {
                index.columns.push_back((const char*)col_name);
              }
            }
            sqlite3_finalize(info_stmt);
          }
          table.indexes.push_back(std::move(index));
        }
      }
      sqlite3_finalize(idx_stmt);
    }
  }
}

void SqliteView::OpenNewQueryTab(RedactorWindow &window, const std::string &initial_sql) {
  auto names = GetTableNames();
  std::string default_table = !names.empty() ? names[0] : "sqlite_master";
  std::string sql = !initial_sql.empty() ? initial_sql :
    "-- SQLite Query Scratchpad\n"
    "-- Write SQL queries and press Ctrl+Enter to execute\n\n"
    "SELECT * FROM " + default_table + " LIMIT 100;\n";

  auto editor = std::make_unique<Editor>(*window.app->lsp_service, window.app->hl, window.res.pack, window.app->ext_registry, "query.sql", sql);
  editor->file_target.filename = "query.sql";
  editor->file_target.is_file = true;
  editor->Focus();
  window.app->editor_controller.editors.push_back(std::move(editor));
  window.app->editor_controller.selected_editor = window.app->editor_controller.editors.size() - 1;
}

// Deprecated Redactor version - kept for transition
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
      vals += "0";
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

void SqliteView::CopyTableDdl(Redactor &redactor, const SqliteTable &table) {
  if (table.ddl_sql.empty()) {
    error_msg = "No DDL found for \"" + table.name + "\"";
    return;
  }
  std::string full_ddl = table.ddl_sql + ";\n";
  SDL_SetClipboardText(full_ddl.c_str());

  // Also insert or append to query.sql editor
  Editor *editor = redactor.GetEditor();
  if (editor && editor->file_target.filename == "query.sql") {
    editor->buffer.Insert(editor->buffer.GetEndCursor(), "\n-- DDL for " + table.name + "\n" + full_ddl);
    editor->cursor_a = editor->buffer.GetEndCursor();
    editor->cursor_b = editor->cursor_a;
    editor->CenterScrollToCursor();
    editor->Focus();
  } else {
    OpenNewQueryTab(redactor, "-- DDL for " + table.name + "\n" + full_ddl);
  }
  status_msg = "✓ Copied DDL for \"" + table.name + "\" to clipboard";
}

void SqliteView::ExportTableData(Redactor &redactor, const SqliteTable &table, bool is_json) {
  ExecuteQuery(redactor, "SELECT * FROM \"" + table.name + "\";");
  std::string out_path = (db_path.empty() ? "export" : db_path) + "_" + table.name + (is_json ? ".json" : ".csv");
  if (is_json) {
    ExportLastResultToJson(out_path);
  } else {
    ExportLastResultToCsv(out_path);
  }
}

void SqliteView::RefreshDiscoveredDatabases(Redactor &redactor) {
  uint64_t now = SDL_GetTicks();
  if (now - last_discovery_time < 2000 && !discovered_dbs.empty()) return;
  last_discovery_time = now;

  std::vector<std::string> found;
  auto check_file = [&](const std::filesystem::path &p) {
    std::string ext = p.extension().string();
    for (char &c : ext) c = (char)std::tolower((unsigned char)c);
    if (ext == ".db" || ext == ".sqlite" || ext == ".sqlite3") {
      std::string path_str = p.string();
      if (std::find(found.begin(), found.end(), path_str) == found.end()) {
        found.push_back(path_str);
      }
    }
  };

  if (redactor.file_tree.has_value()) {
    for (const auto &node : redactor.file_tree->nodes) {
      if (!node.is_directory) {
        check_file(node.path);
      }
    }
  } else {
    std::error_code ec;
    for (const auto &entry : std::filesystem::directory_iterator(".", ec)) {
      if (entry.is_regular_file()) {
        check_file(entry.path());
      }
    }
  }
  discovered_dbs = std::move(found);
}

void SqliteView::ExecuteActiveEditorQuery(RedactorWindow &window) {
  if (!db) {
    window.layout.show_sidebar = true;
    window.sidebar_view = SidebarViewKind::SQLITE;
    error_msg = "No SQLite database connected. Connect or open a database first.";
    return;
  }

  Editor *editor = window.GetEditor();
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

  ExecuteQuery(window, sql_to_run);
}

// Deprecated Redactor version - kept for transition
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
  
  const char *tail = query_text.c_str();
  int statements_executed = 0;
  int total_rows_affected = 0;
  int last_select_rows = 0;
  bool has_select = false;
  bool has_ddl = false;

  std::string csv_result;
  std::string json_result = "[\n";
  std::string latest_table_name;

  while (tail && *tail) {
    // Skip leading whitespace and semicolons
    while (*tail && (std::isspace((unsigned char)*tail) || *tail == ';')) {
      tail++;
    }
    if (!*tail) break;

    sqlite3_stmt *stmt = nullptr;
    const char *next_tail = nullptr;
    int rc = sqlite3_prepare_v2((sqlite3*)db, tail, -1, &stmt, &next_tail);
    if (rc != SQLITE_OK) {
      error_msg = sqlite3_errmsg((sqlite3*)db);
      if (stmt) sqlite3_finalize(stmt);
      return;
    }

    tail = next_tail;
    if (!stmt) continue; // Comment or blank

    statements_executed++;
    int cols = sqlite3_column_count(stmt);

    if (cols == 0) {
      // DDL or DML statement
      int step_rc = sqlite3_step(stmt);
      sqlite3_finalize(stmt);

      if (step_rc != SQLITE_DONE && step_rc != SQLITE_ROW && step_rc != SQLITE_OK) {
        error_msg = sqlite3_errmsg((sqlite3*)db);
        return;
      }

      int changes = sqlite3_changes((sqlite3*)db);
      total_rows_affected += changes;

      std::string stmt_sub(tail ? tail : "");
      std::string upper_q = query_text;
      for (char &c : upper_q) c = (char)std::toupper((unsigned char)c);
      if (upper_q.find("CREATE ") != std::string::npos ||
          upper_q.find("DROP ") != std::string::npos ||
          upper_q.find("ALTER ") != std::string::npos) {
        has_ddl = true;
      }
    } else {
      // Result set query (SELECT, PRAGMA)
      has_select = true;
      last_select_rows = 0;
      csv_result.clear();
      json_result = "[\n";

      // CSV Header
      std::vector<std::string> col_names;
      for (int i = 0; i < cols; i++) {
        const char *cname = sqlite3_column_name(stmt, i);
        col_names.push_back(cname ? cname : "");
        csv_result += col_names.back();
        if (i < cols - 1) csv_result += ",";
      }
      csv_result += "\n";

      // Rows
      while (sqlite3_step(stmt) == SQLITE_ROW) {
        if (last_select_rows > 0) json_result += ",\n";
        json_result += "  {";

        for (int i = 0; i < cols; i++) {
          const unsigned char *text = sqlite3_column_text(stmt, i);
          std::string val = text ? (const char*)text : "";

          // CSV formatting with quote escaping
          bool needs_quotes = val.find(',') != std::string::npos || val.find('\n') != std::string::npos || val.find('"') != std::string::npos;
          if (needs_quotes) {
            size_t pos = 0;
            std::string qval = val;
            while ((pos = qval.find('"', pos)) != std::string::npos) {
              qval.replace(pos, 1, "\"\"");
              pos += 2;
            }
            csv_result += "\"" + qval + "\"";
          } else {
            csv_result += val;
          }
          if (i < cols - 1) csv_result += ",";

          // JSON formatting
          std::string json_val = val;
          size_t jpos = 0;
          while ((jpos = json_val.find('"', jpos)) != std::string::npos) {
            json_val.replace(jpos, 1, "\\\"");
            jpos += 2;
          }
          json_result += "\"" + col_names[i] + "\": \"" + json_val + "\"";
          if (i < cols - 1) json_result += ", ";
        }
        csv_result += "\n";
        json_result += "}";
        last_select_rows++;
      }
      json_result += "\n]\n";
      sqlite3_finalize(stmt);

      // Extract table name from query
      std::string upper_q = query_text;
      for (char &c : upper_q) c = (char)std::toupper((unsigned char)c);
      size_t from_pos = upper_q.find("FROM ");
      if (from_pos != std::string::npos) {
        size_t name_start = upper_q.find_first_not_of(" \t`\"[", from_pos + 5);
        if (name_start != std::string::npos) {
          size_t name_end = upper_q.find_first_of(" \t\r\n;`\"]", name_start);
          latest_table_name = query_text.substr(name_start, (name_end != std::string::npos) ? (name_end - name_start) : std::string::npos);
        }
      }
    }
  }

  auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start_time).count();
  double ms = (double)elapsed / 1000.0;
  char time_str[32];
  snprintf(time_str, sizeof(time_str), "%.1f", ms);

  if (has_ddl) {
    LoadTables(); // Auto-reload schema on DDL execution
  }

  // Format status message
  if (has_select) {
    status_msg = "✓ " + std::to_string(last_select_rows) + " rows returned in " + time_str + " ms";
    if (statements_executed > 1) {
      status_msg += " (" + std::to_string(statements_executed) + " statements)";
    }
    last_result_csv = csv_result;
    last_result_json = json_result;
    last_result_table = latest_table_name.empty() ? "result" : latest_table_name;

    std::string tab_title = latest_table_name.empty() ? "[SQL Result]" : ("[SQL] " + latest_table_name);

    // Tab Reuse logic
    Editor *target_editor = nullptr;
    if (reuse_result_tab) {
      for (size_t i = 0; i < redactor.editor_controller.editors.size(); i++) {
        auto &ed = redactor.editor_controller.editors[i];
        if (ed->file_target.filename.rfind("[SQL", 0) == 0) {
          target_editor = ed.get();
          redactor.editor_controller.selected_editor = i;
          break;
        }
      }
    }

    if (target_editor) {
      target_editor->buffer.Remove(target_editor->buffer.GetWholeRange());
      target_editor->buffer.Insert({0, 0}, last_result_csv);
      target_editor->file_target.filename = tab_title;
      target_editor->file_target.is_file = true;
      if (target_editor->table_view) {
        delete target_editor->table_view;
        target_editor->table_view = nullptr;
      }
      target_editor->ToggleTableView(redactor.res.pack);
      target_editor->Focus();
    } else {
      auto editor = std::make_unique<Editor>(*redactor.lsp_service, redactor.hl, redactor.res.pack, redactor.ext_registry, tab_title, last_result_csv);
      editor->ToggleTableView(redactor.res.pack);
      editor->Focus();
      redactor.editor_controller.editors.push_back(std::move(editor));
      redactor.editor_controller.selected_editor = redactor.editor_controller.editors.size() - 1;
    }
  } else {
    status_msg = "✓ " + std::to_string(statements_executed) + " statement(s) executed (" + std::to_string(total_rows_affected) + " rows affected in " + time_str + " ms)";
  }

  // Record in query_history
  SqliteHistoryEntry hist;
  hist.sql = query;
  hist.duration_ms = ms;
  hist.rows = has_select ? last_select_rows : total_rows_affected;
  hist.success = error_msg.empty();

  auto now_tp = std::chrono::system_clock::now();
  auto now_c = std::chrono::system_clock::to_time_t(now_tp);
  char tbuf[32];
  if (struct tm *tm_info = std::localtime(&now_c)) {
    std::strftime(tbuf, sizeof(tbuf), "%H:%M:%S", tm_info);
    hist.timestamp = tbuf;
  }
  query_history.insert(query_history.begin(), std::move(hist));
  if (query_history.size() > 50) {
    query_history.pop_back();
  }
}

// RedactorWindow version of ExecuteQuery
void SqliteView::ExecuteQuery(RedactorWindow &window, const std::string &query_text) {
  if (!db) {
    error_msg = "No database connected.";
    return;
  }
  error_msg.clear();
  status_msg.clear();

  auto start_time = std::chrono::steady_clock::now();

  const char *tail = query_text.c_str();
  int statements_executed = 0;
  int total_rows_affected = 0;
  int last_select_rows = 0;
  bool has_select = false;
  bool has_ddl = false;

  std::string csv_result;
  std::string json_result = "[\n";
  std::string latest_table_name;

  while (tail && *tail) {
    while (*tail && (std::isspace((unsigned char)*tail) || *tail == ';')) {
      tail++;
    }
    if (!*tail) break;

    sqlite3_stmt *stmt = nullptr;
    const char *next_tail = nullptr;
    int rc = sqlite3_prepare_v2((sqlite3*)db, tail, -1, &stmt, &next_tail);
    if (rc != SQLITE_OK) {
      error_msg = sqlite3_errmsg((sqlite3*)db);
      if (stmt) sqlite3_finalize(stmt);
      return;
    }

    tail = next_tail;
    if (!stmt) continue;

    statements_executed++;
    int cols = sqlite3_column_count(stmt);

    if (cols == 0) {
      int step_rc = sqlite3_step(stmt);
      sqlite3_finalize(stmt);

      if (step_rc != SQLITE_DONE && step_rc != SQLITE_ROW && step_rc != SQLITE_OK) {
        error_msg = sqlite3_errmsg((sqlite3*)db);
        return;
      }

      int changes = sqlite3_changes((sqlite3*)db);
      total_rows_affected += changes;

      std::string upper_q = query_text;
      for (char &c : upper_q) c = (char)std::toupper((unsigned char)c);
      if (upper_q.find("CREATE ") != std::string::npos ||
          upper_q.find("DROP ") != std::string::npos ||
          upper_q.find("ALTER ") != std::string::npos) {
        has_ddl = true;
      }
    } else {
      has_select = true;
      last_select_rows = 0;
      csv_result.clear();
      json_result = "[\n";

      std::vector<std::string> col_names;
      for (int i = 0; i < cols; i++) {
        const char *cname = sqlite3_column_name(stmt, i);
        col_names.push_back(cname ? cname : "");
        csv_result += col_names.back();
        if (i < cols - 1) csv_result += ",";
      }
      csv_result += "\n";

      while (sqlite3_step(stmt) == SQLITE_ROW) {
        if (last_select_rows > 0) json_result += ",\n";
        json_result += "  {";

        for (int i = 0; i < cols; i++) {
          const unsigned char *text = sqlite3_column_text(stmt, i);
          std::string val = text ? (const char*)text : "";

          bool needs_quotes = val.find(',') != std::string::npos || val.find('\n') != std::string::npos || val.find('"') != std::string::npos;
          if (needs_quotes) {
            size_t pos = 0;
            std::string qval = val;
            while ((pos = qval.find('"', pos)) != std::string::npos) {
              qval.replace(pos, 1, "\"\"");
              pos += 2;
            }
            csv_result += "\"" + qval + "\"";
          } else {
            csv_result += val;
          }
          if (i < cols - 1) csv_result += ",";

          json_result += "\"" + col_names[i] + "\": \"" + val + "\"";
          if (i < cols - 1) json_result += ", ";
        }
        csv_result += "\n";
        json_result += "}";
        last_select_rows++;
      }
      json_result += "\n]\n";
      sqlite3_finalize(stmt);

      std::string upper_q = query_text;
      for (char &c : upper_q) c = (char)std::toupper((unsigned char)c);
      size_t from_pos = upper_q.find("FROM ");
      if (from_pos != std::string::npos) {
        size_t name_start = upper_q.find_first_not_of(" \t`\"[", from_pos + 5);
        if (name_start != std::string::npos) {
          size_t name_end = upper_q.find_first_of(" \t\r\n;`\"]", name_start);
          latest_table_name = query_text.substr(name_start, (name_end != std::string::npos) ? (name_end - name_start) : std::string::npos);
        }
      }
    }
  }

  auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start_time).count();
  double ms = (double)elapsed / 1000.0;
  char time_str[32];
  snprintf(time_str, sizeof(time_str), "%.1f", ms);

  if (has_ddl) {
    LoadTables();
  }

  if (has_select) {
    status_msg = "✓ " + std::to_string(last_select_rows) + " rows returned in " + time_str + " ms";
    if (statements_executed > 1) {
      status_msg += " (" + std::to_string(statements_executed) + " statements)";
    }
    last_result_csv = csv_result;
    last_result_json = json_result;
    last_result_table = latest_table_name.empty() ? "result" : latest_table_name;

    std::string tab_title = latest_table_name.empty() ? "[SQL Result]" : ("[SQL] " + latest_table_name);

    Editor *target_editor = nullptr;
    if (reuse_result_tab) {
      for (size_t i = 0; i < window.app->editor_controller.editors.size(); i++) {
        auto &ed = window.app->editor_controller.editors[i];
        if (ed->file_target.filename.rfind("[SQL", 0) == 0) {
          target_editor = ed.get();
          window.app->editor_controller.selected_editor = i;
          break;
        }
      }
    }

    if (target_editor) {
      target_editor->buffer.Remove(target_editor->buffer.GetWholeRange());
      target_editor->buffer.Insert({0, 0}, last_result_csv);
      target_editor->file_target.filename = tab_title;
      target_editor->file_target.is_file = true;
      if (target_editor->table_view) {
        delete target_editor->table_view;
        target_editor->table_view = nullptr;
      }
      target_editor->ToggleTableView(window.res.pack);
      target_editor->Focus();
    } else {
      auto editor = std::make_unique<Editor>(*window.app->lsp_service, window.app->hl, window.res.pack, window.app->ext_registry, tab_title, last_result_csv);
      editor->ToggleTableView(window.res.pack);
      editor->Focus();
      window.app->editor_controller.editors.push_back(std::move(editor));
      window.app->editor_controller.selected_editor = window.app->editor_controller.editors.size() - 1;
    }
  } else {
    status_msg = "✓ " + std::to_string(statements_executed) + " statement(s) executed (" + std::to_string(total_rows_affected) + " rows affected in " + time_str + " ms)";
  }

  SqliteHistoryEntry hist;
  hist.sql = query_text;
  hist.duration_ms = ms;
  hist.rows = has_select ? last_select_rows : total_rows_affected;
  hist.success = error_msg.empty();

  auto now_tp = std::chrono::system_clock::now();
  auto now_c = std::chrono::system_clock::to_time_t(now_tp);
  char tbuf[32];
  if (struct tm *tm_info = std::localtime(&now_c)) {
    std::strftime(tbuf, sizeof(tbuf), "%H:%M:%S", tm_info);
    hist.timestamp = tbuf;
  }
  query_history.insert(query_history.begin(), std::move(hist));
  if (query_history.size() > 50) {
    query_history.pop_back();
  }
}

bool SqliteView::ExportLastResultToCsv(const std::string &filepath) {
  if (last_result_csv.empty()) {
    error_msg = "No query result available to export.";
    return false;
  }
  std::ofstream file(filepath);
  if (!file.is_open()) {
    error_msg = "Failed to write to " + filepath;
    return false;
  }
  file << last_result_csv;
  file.close();
  status_msg = "✓ Exported results to " + filepath;
  return true;
}

bool SqliteView::ExportLastResultToJson(const std::string &filepath) {
  if (last_result_json.empty()) {
    error_msg = "No query result available to export.";
    return false;
  }
  std::ofstream file(filepath);
  if (!file.is_open()) {
    error_msg = "Failed to write to " + filepath;
    return false;
  }
  file << last_result_json;
  file.close();
  status_msg = "✓ Exported results to " + filepath;
  return true;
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

  if (!db) {
    RefreshDiscoveredDatabases(redactor);
    if (!discovered_dbs.empty()) {
      ui.InsertGap(0, 8);
      ui.MediaText("font.ui", "Discovered in Workspace:", 0xAAAAAAFF);
      ui.InsertGap(0, 4);
      for (const auto &disc_path : discovered_dbs) {
        std::string filename = std::filesystem::path(disc_path).filename().string();
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          std::string disc_btn = "disc_" + disc_path;
          if (Button(ui, disc_btn.c_str())) {
            Connect(disc_path);
          }
          ui.MediaText("font.ui", ("📁 " + filename).c_str(), 0x7AA2F7FF);
        ui.End();
        ui.InsertGap(0, 2);
      }
    }

    if (!recent_dbs.empty()) {
      ui.InsertGap(0, 8);
      ui.MediaText("font.ui", "Recent Databases:", 0xAAAAAAFF);
      ui.InsertGap(0, 4);
      for (const auto &rec_path : recent_dbs) {
        std::string filename = std::filesystem::path(rec_path).filename().string();
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          std::string rec_btn = "rec_" + rec_path;
          if (Button(ui, rec_btn.c_str())) {
            Connect(rec_path);
          }
          ui.MediaText("font.ui", filename.c_str(), 0xBB9AF7FF);
          ui.InsertGap(6, 0);
          ui.MediaText("font.ui", rec_path.c_str(), 0x666666FF);
        ui.End();
        ui.InsertGap(0, 2);
      }
    }
  }
  
  if (db) {
    ui.InsertGap(0, 6);

    // New SQL Query Button + Tab Mode Toggle
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
      if (Button(ui, "+ New Query")) {
        OpenNewQueryTab(redactor);
      }
      ui.InsertGap(6, 0);
      std::string tab_mode_btn = reuse_result_tab ? "Tab: Reuse" : "Tab: New";
      if (Button(ui, tab_mode_btn.c_str())) {
        reuse_result_tab = !reuse_result_tab;
      }
    ui.End();
    ui.InsertGap(0, 6);

    // Export row if results exist
    if (!last_result_csv.empty()) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.MediaText("font.ui", "Export:", 0x888888FF);
        ui.InsertGap(6, 0);
        if (Button(ui, "CSV")) {
          std::string default_out = (db_path.empty() ? "query_result" : db_path) + "_" + last_result_table + ".csv";
          ExportLastResultToCsv(default_out);
        }
        ui.InsertGap(6, 0);
        if (Button(ui, "JSON")) {
          std::string default_out = (db_path.empty() ? "query_result" : db_path) + "_" + last_result_table + ".json";
          ExportLastResultToJson(default_out);
        }
      ui.End();
      ui.InsertGap(0, 6);
    }

    // Query History Section
    if (!query_history.empty()) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPointerCursor();
        std::string hist_chev = history_expanded ? "v " : "> ";
        std::string hist_hdr = hist_chev + "Recent Queries (" + std::to_string(query_history.size()) + ")";
        if (Button(ui, "toggle_hist")) {
          history_expanded = !history_expanded;
        }
        ui.MediaText("font.ui", hist_hdr.c_str(), 0xAAAAAAFF);
        ui.Spring(1);
        if (history_expanded && Button(ui, "Clear")) {
          query_history.clear();
        }
      ui.End();
      ui.InsertGap(0, 4);

      if (history_expanded) {
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          for (size_t h_idx = 0; h_idx < std::min(query_history.size(), (size_t)8); h_idx++) {
            const auto &h = query_history[h_idx];
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              ui.SetPadding(2, 2);
              if (h.success) {
                ui.MediaText("font.ui", "✓ ", 0x73D216FF);
              } else {
                ui.MediaText("font.ui", "✗ ", 0xFF6666FF);
              }
              // Quick Run button
              std::string run_btn_id = "hrun_" + std::to_string(h_idx);
              if (Button(ui, run_btn_id.c_str())) {
                ExecuteQuery(redactor, h.sql);
              }
              ui.MediaText("font.ui", "▶ ", 0x7AA2F7FF);
              
              // Click to load into editor
              std::string load_btn_id = "hload_" + std::to_string(h_idx);
              if (Button(ui, load_btn_id.c_str())) {
                Editor *ed = redactor.GetEditor();
                if (ed && ed->file_target.filename == "query.sql") {
                  ed->buffer.Remove(ed->buffer.GetWholeRange());
                  ed->buffer.Insert({0, 0}, h.sql);
                  ed->Focus();
                } else {
                  OpenNewQueryTab(redactor, h.sql);
                }
              }
              std::string preview = h.sql;
              std::replace(preview.begin(), preview.end(), '\n', ' ');
              if (preview.size() > 22) preview = preview.substr(0, 22) + "...";
              ui.MediaText("font.ui", preview.c_str(), 0xDDDDDDFF);
              
              ui.Spring(1);
              char dur_str[16];
              snprintf(dur_str, sizeof(dur_str), "%.1fms", h.duration_ms);
              ui.MediaText("font.ui", dur_str, 0x666666FF);
            ui.End();
            ui.InsertGap(0, 1);
          }
        ui.End();
        ui.InsertGap(0, 4);
      }
    }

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

            if (Button(ui, ("ddl_" + table.name).c_str())) {
              CopyTableDdl(redactor, table);
            }
            ui.MediaText("font.ui", "DDL", 0x7DCFFFFF);
            ui.InsertGap(6, 0);

            if (!table.is_view) {
              if (Button(ui, ("exp_" + table.name).c_str())) {
                ExportTableData(redactor, table, false);
              }
              ui.MediaText("font.ui", "Export", 0xF7768EFF);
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

              // Foreign Key badge
              if (!col.fk_target.empty()) {
                ui.InsertGap(4, 0);
                std::string fk_str = "[FK -> " + col.fk_target + "]";
                ui.MediaText("font.ui", fk_str.c_str(), 0xBB9AF7FF);
              }

              // Default value
              if (!col.default_val.empty()) {
                ui.InsertGap(4, 0);
                std::string def_text = "=" + col.default_val;
                ui.MediaText("font.ui", def_text.c_str(), 0x666666FF);
              }
            ui.End();
          }

          // Indexes collapsible section
          if (!table.indexes.empty()) {
            ui.InsertGap(0, 2);
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
              ui.SetPadding(2, 2);
              ui.InsertGap(18, 0);
              std::string idx_chev_id = "idx_chev_" + table.name;
              std::string idx_chev = table.indexes_expanded ? "v " : "> ";
              if (Button(ui, idx_chev_id.c_str())) {
                table.indexes_expanded = !table.indexes_expanded;
              }
              ui.MediaText("font.ui", (idx_chev + "Indexes (" + std::to_string(table.indexes.size()) + ")").c_str(), 0x888888FF);
            ui.End();

            if (table.indexes_expanded) {
              for (const auto &idx : table.indexes) {
                ui.BeginRow();
                  ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
                  ui.SetPadding(2, 1);
                  ui.InsertGap(26, 0);
                  if (idx.is_unique) {
                    ui.MediaText("font.ui", "[UNIQ] ", 0xE0AF68FF);
                  } else {
                    ui.MediaText("font.ui", "[IDX] ", 0x7AA2F7FF);
                  }
                  ui.MediaText("font.ui", idx.name.c_str(), 0xCCCCCCFF);
                  if (!idx.columns.empty()) {
                    std::string col_list = " (";
                    for (size_t c = 0; c < idx.columns.size(); c++) {
                      col_list += idx.columns[c];
                      if (c + 1 < idx.columns.size()) col_list += ", ";
                    }
                    col_list += ")";
                    ui.MediaText("font.ui", col_list.c_str(), 0x666666FF);
                  }
                ui.End();
              }
            }
          }
        }
        ui.InsertGap(0, 2);
      }
    ui.End();
  }
  
  ui.End();
}

void SqliteView::Draw(RedactorWindow &window, UiBuilder &ui, ResourcePack &res) {
  // Temporary stub - SQLite view needs additional work for RedactorWindow transition
  // The main complexity is that the original Draw() function is tightly coupled to Redactor
  ui.SetPadding(10, 10);
  ui.MediaText("font.ui", "SQLite View (requires RedactorWindow transition)", 0xFFFFFFFF);
}
