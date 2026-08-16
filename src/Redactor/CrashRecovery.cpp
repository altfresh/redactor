#include "CrashRecovery.hpp"
#include "Redactor/EditorController.hpp"
#include "TextEngine/Editor.hpp"
#include "Doctor/Doctor.hpp"
#include "sqlite3.h"

CrashRecovery::CrashRecovery() = default;

CrashRecovery::~CrashRecovery() {
  if (sqlite_db) {
    sqlite3_close((sqlite3*)sqlite_db);
  }
}

bool CrashRecovery::Init(const std::string &project_root) {
  if (project_root.empty()) return false;
  
  db_path = project_root + "/.redactor_history.db";
  
  int rc = sqlite3_open(db_path.c_str(), (sqlite3**)&sqlite_db);
  if (rc != SQLITE_OK) {
    Doctor::LogError("Cannot open history DB: %s", sqlite3_errmsg((sqlite3*)sqlite_db));
    return false;
  }
  
  const char *sql = "CREATE TABLE IF NOT EXISTS unsaved_files ("
                    "filepath TEXT PRIMARY KEY, "
                    "contents TEXT, "
                    "cursor_line INTEGER, "
                    "cursor_col INTEGER);";
  
  char *err_msg = nullptr;
  rc = sqlite3_exec((sqlite3*)sqlite_db, sql, nullptr, nullptr, &err_msg);
  if (rc != SQLITE_OK) {
    Doctor::LogError("Failed to create history table: %s", err_msg);
    sqlite3_free(err_msg);
    return false;
  }
  
  return true;
}

void CrashRecovery::SaveDirtyBuffers(EditorController &controller) {
  if (!sqlite_db) return;
  
  for (size_t i = 0; i < controller.editors.size(); i++) {
    auto &ed = controller.editors[i];
    if (ed->is_dirty && !ed->file_target.filename.empty()) {
      std::string content = ed->buffer.GetRange(ed->buffer.GetWholeRange());
      
      const char *sql = "INSERT OR REPLACE INTO unsaved_files (filepath, contents, cursor_line, cursor_col) "
                        "VALUES (?, ?, ?, ?);";
      
      sqlite3_stmt *stmt;
      if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, ed->file_target.filename.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, content.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt, 3, ed->cursor_a.line);
        sqlite3_bind_int(stmt, 4, ed->cursor_a.column);
        
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
      }
    }
  }
}

void CrashRecovery::ClearBuffer(const std::string &filepath) {
  if (!sqlite_db || filepath.empty()) return;
  
  const char *sql = "DELETE FROM unsaved_files WHERE filepath = ?;";
  sqlite3_stmt *stmt;
  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_step(stmt);
    sqlite3_finalize(stmt);
  }
}

std::optional<CrashRecovery::UnsavedData> CrashRecovery::LoadBuffer(const std::string &filepath) {
  if (!sqlite_db || filepath.empty()) return std::nullopt;
  
  const char *sql = "SELECT contents, cursor_line, cursor_col FROM unsaved_files WHERE filepath = ?;";
  sqlite3_stmt *stmt;
  std::optional<UnsavedData> result;
  
  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);
    
    if (sqlite3_step(stmt) == SQLITE_ROW) {
      UnsavedData data;
      const unsigned char *text = sqlite3_column_text(stmt, 0);
      if (text) {
        data.contents = (const char *)text;
      }
      data.cursor_line = sqlite3_column_int(stmt, 1);
      data.cursor_col = sqlite3_column_int(stmt, 2);
      result = data;
    }
    sqlite3_finalize(stmt);
  }
  
  return result;
}
