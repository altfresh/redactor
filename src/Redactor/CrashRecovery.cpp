#include "CrashRecovery.hpp"
#include "Redactor/EditorController.hpp"
#include "TextEngine/Editor.hpp"
#include "Doctor/Doctor.hpp"
#include "sqlite3.h"
#include <chrono>
#include <iostream>

CrashRecovery::CrashRecovery() = default;

CrashRecovery::~CrashRecovery() {
  Close();
}

void CrashRecovery::Close() {
  if (sqlite_db) {
    sqlite3_close((sqlite3*)sqlite_db);
    sqlite_db = nullptr;
  }
}

bool CrashRecovery::Init(const std::string &project_root) {
  if (project_root.empty()) return false;
  return InitWithDbPath(project_root + "/.redactor_history.db");
}

bool CrashRecovery::InitWithDbPath(const std::string &explicit_db_path) {
  if (explicit_db_path.empty()) return false;
  Close();

  db_path = explicit_db_path;
  int rc = sqlite3_open(db_path.c_str(), (sqlite3**)&sqlite_db);
  if (rc != SQLITE_OK) {
    Doctor::LogError("Cannot open history DB: %s", sqlite3_errmsg((sqlite3*)sqlite_db));
    sqlite_db = nullptr;
    return false;
  }

  const char *sql = 
    "CREATE TABLE IF NOT EXISTS unsaved_files ("
    "  filepath TEXT PRIMARY KEY, "
    "  contents TEXT, "
    "  cursor_line INTEGER, "
    "  cursor_col INTEGER"
    ");"
    "CREATE TABLE IF NOT EXISTS file_history ("
    "  id INTEGER PRIMARY KEY AUTOINCREMENT, "
    "  filepath TEXT NOT NULL, "
    "  timestamp INTEGER NOT NULL, "
    "  contents TEXT NOT NULL, "
    "  change_summary TEXT"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_file_history_path ON file_history(filepath, timestamp DESC);"
    "CREATE TABLE IF NOT EXISTS session_state ("
    "  key TEXT PRIMARY KEY, "
    "  value TEXT"
    ");";

  char *err_msg = nullptr;
  rc = sqlite3_exec((sqlite3*)sqlite_db, sql, nullptr, nullptr, &err_msg);
  if (rc != SQLITE_OK) {
    Doctor::LogError("Failed to create history tables: %s", err_msg);
    sqlite3_free(err_msg);
    return false;
  }

  return true;
}

void CrashRecovery::SaveBufferSnapshot(const std::string &filepath, const std::string &contents, int line, int col) {
  if (!sqlite_db || filepath.empty()) return;

  const char *sql = "INSERT OR REPLACE INTO unsaved_files (filepath, contents, cursor_line, cursor_col) "
                    "VALUES (?, ?, ?, ?);";
  sqlite3_stmt *stmt;
  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, contents.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, line);
    sqlite3_bind_int(stmt, 4, col);
    sqlite3_step(stmt);
    sqlite3_finalize(stmt);
  }
}

void CrashRecovery::SaveDirtyBuffers(EditorController &controller) {
  if (!sqlite_db) return;

  for (size_t i = 0; i < controller.editors.size(); i++) {
    auto &ed = controller.editors[i];
    if (ed->is_dirty && !ed->file_target.filename.empty() && !ed->is_home && !ed->is_settings && !ed->is_keybindings && !ed->is_diff && !ed->review) {
      std::string content = ed->buffer.GetRange(ed->buffer.GetWholeRange());
      SaveBufferSnapshot(ed->file_target.filename, content, ed->cursor_a.line, ed->cursor_a.column);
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

void CrashRecovery::ClearAllUnsaved() {
  if (!sqlite_db) return;
  sqlite3_exec((sqlite3*)sqlite_db, "DELETE FROM unsaved_files;", nullptr, nullptr, nullptr);
}

std::optional<CrashRecovery::UnsavedData> CrashRecovery::LoadBuffer(const std::string &filepath) {
  if (!sqlite_db || filepath.empty()) return std::nullopt;

  const char *sql = "SELECT filepath, contents, cursor_line, cursor_col FROM unsaved_files WHERE filepath = ?;";
  sqlite3_stmt *stmt;
  std::optional<UnsavedData> result;

  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);

    if (sqlite3_step(stmt) == SQLITE_ROW) {
      UnsavedData data;
      const unsigned char *path_text = sqlite3_column_text(stmt, 0);
      if (path_text) data.filepath = (const char *)path_text;

      const unsigned char *text = sqlite3_column_text(stmt, 1);
      if (text) data.contents = (const char *)text;

      data.cursor_line = sqlite3_column_int(stmt, 2);
      data.cursor_col = sqlite3_column_int(stmt, 3);
      result = data;
    }
    sqlite3_finalize(stmt);
  }

  return result;
}

std::vector<CrashRecovery::UnsavedData> CrashRecovery::GetUnsavedFiles() {
  std::vector<UnsavedData> list;
  if (!sqlite_db) return list;

  const char *sql = "SELECT filepath, contents, cursor_line, cursor_col FROM unsaved_files ORDER BY filepath ASC;";
  sqlite3_stmt *stmt;
  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
    while (sqlite3_step(stmt) == SQLITE_ROW) {
      UnsavedData data;
      const unsigned char *path_text = sqlite3_column_text(stmt, 0);
      if (path_text) data.filepath = (const char *)path_text;

      const unsigned char *text = sqlite3_column_text(stmt, 1);
      if (text) data.contents = (const char *)text;

      data.cursor_line = sqlite3_column_int(stmt, 2);
      data.cursor_col = sqlite3_column_int(stmt, 3);
      list.push_back(std::move(data));
    }
    sqlite3_finalize(stmt);
  }

  return list;
}

bool CrashRecovery::RecordHistory(const std::string &filepath, const std::string &contents, const std::string &summary) {
  if (!sqlite_db || filepath.empty()) return false;

  auto now = std::chrono::duration_cast<std::chrono::seconds>(
    std::chrono::system_clock::now().time_since_epoch()).count();

  const char *sql = "INSERT INTO file_history (filepath, timestamp, contents, change_summary) VALUES (?, ?, ?, ?);";
  sqlite3_stmt *stmt;
  bool ok = false;
  int rc = sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr);
  if (rc == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)now);
    sqlite3_bind_text(stmt, 3, contents.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, summary.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(stmt) == SQLITE_DONE) {
      ok = true;
    } else {
      Doctor::LogError("RecordHistory step failed: %s", sqlite3_errmsg((sqlite3*)sqlite_db));
    }
    sqlite3_finalize(stmt);
  } else {
    Doctor::LogError("RecordHistory prepare error: %s", sqlite3_errmsg((sqlite3*)sqlite_db));
  }

  if (ok) {
    PruneHistory(filepath, 50);
  }
  return ok;
}

std::vector<CrashRecovery::HistoryEntry> CrashRecovery::GetHistory(const std::string &filepath, int limit) {
  std::vector<HistoryEntry> list;
  if (!sqlite_db || filepath.empty()) return list;

  const char *sql = "SELECT id, filepath, timestamp, contents, change_summary FROM file_history "
                    "WHERE filepath = ? ORDER BY timestamp DESC, id DESC LIMIT ?;";
  sqlite3_stmt *stmt;
  int rc = sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr);
  if (rc == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, limit > 0 ? limit : 50);

    while (sqlite3_step(stmt) == SQLITE_ROW) {
      HistoryEntry entry;
      entry.id = sqlite3_column_int64(stmt, 0);
      const unsigned char *path_text = sqlite3_column_text(stmt, 1);
      if (path_text) entry.filepath = (const char *)path_text;
      entry.timestamp = sqlite3_column_int64(stmt, 2);
      const unsigned char *content_text = sqlite3_column_text(stmt, 3);
      if (content_text) entry.contents = (const char *)content_text;
      const unsigned char *summary_text = sqlite3_column_text(stmt, 4);
      if (summary_text) entry.change_summary = (const char *)summary_text;

      list.push_back(std::move(entry));
    }
    sqlite3_finalize(stmt);
  }

  return list;
}

std::optional<CrashRecovery::HistoryEntry> CrashRecovery::GetHistoryEntry(int64_t id) {
  if (!sqlite_db || id <= 0) return std::nullopt;

  const char *sql = "SELECT id, filepath, timestamp, contents, change_summary FROM file_history WHERE id = ?;";
  sqlite3_stmt *stmt;
  std::optional<HistoryEntry> result;

  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)id);
    if (sqlite3_step(stmt) == SQLITE_ROW) {
      HistoryEntry entry;
      entry.id = sqlite3_column_int64(stmt, 0);
      const unsigned char *path_text = sqlite3_column_text(stmt, 1);
      if (path_text) entry.filepath = (const char *)path_text;
      entry.timestamp = sqlite3_column_int64(stmt, 2);
      const unsigned char *content_text = sqlite3_column_text(stmt, 3);
      if (content_text) entry.contents = (const char *)content_text;
      const unsigned char *summary_text = sqlite3_column_text(stmt, 4);
      if (summary_text) entry.change_summary = (const char *)summary_text;
      result = entry;
    }
    sqlite3_finalize(stmt);
  }

  return result;
}

bool CrashRecovery::PruneHistory(const std::string &filepath, int keep_count) {
  if (!sqlite_db || filepath.empty() || keep_count <= 0) return false;

  const char *sql = "DELETE FROM file_history WHERE filepath = ? AND id NOT IN ("
                    "  SELECT id FROM ("
                    "    SELECT id FROM file_history WHERE filepath = ? ORDER BY timestamp DESC, id DESC LIMIT ?"
                    "  )"
                    ");";
  sqlite3_stmt *stmt;
  bool ok = false;
  int rc = sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr);
  if (rc == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, filepath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, keep_count);
    if (sqlite3_step(stmt) == SQLITE_DONE) {
      ok = true;
    }
    sqlite3_finalize(stmt);
  } else {
    Doctor::LogError("PruneHistory error: %s", sqlite3_errmsg((sqlite3*)sqlite_db));
  }
  return ok;
}

bool CrashRecovery::SetSessionState(const std::string &key, const std::string &value) {
  if (!sqlite_db || key.empty()) return false;

  const char *sql = "INSERT OR REPLACE INTO session_state (key, value) VALUES (?, ?);";
  sqlite3_stmt *stmt;
  bool ok = false;
  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(stmt) == SQLITE_DONE) {
      ok = true;
    }
    sqlite3_finalize(stmt);
  }
  return ok;
}

std::optional<std::string> CrashRecovery::GetSessionState(const std::string &key) {
  if (!sqlite_db || key.empty()) return std::nullopt;

  const char *sql = "SELECT value FROM session_state WHERE key = ?;";
  sqlite3_stmt *stmt;
  std::optional<std::string> result;
  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(stmt) == SQLITE_ROW) {
      const unsigned char *val = sqlite3_column_text(stmt, 0);
      if (val) {
        result = (const char *)val;
      }
    }
    sqlite3_finalize(stmt);
  }
  return result;
}

bool CrashRecovery::RemoveSessionState(const std::string &key) {
  if (!sqlite_db || key.empty()) return false;

  const char *sql = "DELETE FROM session_state WHERE key = ?;";
  sqlite3_stmt *stmt;
  bool ok = false;
  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(stmt) == SQLITE_DONE) {
      ok = true;
    }
    sqlite3_finalize(stmt);
  }
  return ok;
}
