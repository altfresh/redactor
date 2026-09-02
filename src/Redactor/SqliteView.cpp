#include "SqliteView.hpp"
#include "Redactor.hpp"
#include "UI/Builder.hpp"
#include "Button.hpp"
#include "sqlite3.h"

SqliteView::~SqliteView() {
  Disconnect();
}

void SqliteView::Connect(const std::string &path) {
  Disconnect();
  error_msg.clear();
  
  if (sqlite3_open(path.c_str(), (sqlite3**)&db) != SQLITE_OK) {
    error_msg = sqlite3_errmsg((sqlite3*)db);
    Disconnect();
    return;
  }
  
  LoadTables();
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
  
  const char *sql = "SELECT name FROM sqlite_master WHERE type='table';";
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

void SqliteView::ExecuteQuery(Redactor &redactor, const std::string &query) {
  if (!db) return;
  error_msg.clear();
  
  sqlite3_stmt *stmt;
  if (sqlite3_prepare_v2((sqlite3*)db, query.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    error_msg = sqlite3_errmsg((sqlite3*)db);
    return;
  }
  
  std::string csv = "";
  int cols = sqlite3_column_count(stmt);
  
  for (int i = 0; i < cols; i++) {
    csv += sqlite3_column_name(stmt, i);
    if (i < cols - 1) csv += ",";
  }
  csv += "\n";
  
  while (sqlite3_step(stmt) == SQLITE_ROW) {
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
  
  auto editor = std::make_unique<Editor>(*redactor.lsp_service, redactor.hl, redactor.res.pack, redactor.ext_registry, "Query Result", csv);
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
  
  if (db) {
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
