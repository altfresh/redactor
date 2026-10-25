#include "CrashRecovery.hpp"
#include "Redactor/EditorController.hpp"
#include "TextEngine/Editor.hpp"
#include "Doctor/Doctor.hpp"
#include "Redactor/SqliteStmt.hpp"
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
    "  cursor_col INTEGER, "
    "  disk_mtime INTEGER, "
    "  disk_size INTEGER, "
    "  disk_hash INTEGER"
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

  SqliteErrMsg err_msg;
  rc = sqlite3_exec((sqlite3*)sqlite_db, sql, nullptr, nullptr, err_msg.ptr());
  if (rc != SQLITE_OK) {
    Doctor::LogError("Failed to create history tables: %s", err_msg.get());
    return false;
  }

  // Migrate older databases missing disk tracking columns
  sqlite3_exec((sqlite3*)sqlite_db, "ALTER TABLE unsaved_files ADD COLUMN disk_mtime INTEGER;", nullptr, nullptr, nullptr);
  sqlite3_exec((sqlite3*)sqlite_db, "ALTER TABLE unsaved_files ADD COLUMN disk_size INTEGER;", nullptr, nullptr, nullptr);
  sqlite3_exec((sqlite3*)sqlite_db, "ALTER TABLE unsaved_files ADD COLUMN disk_hash INTEGER;", nullptr, nullptr, nullptr);

  return true;
}

void CrashRecovery::SaveBufferSnapshot(const std::string &filepath, const std::string &contents, int line, int col,
                                      bool has_disk_record,
                                      std::optional<FS::FileStamp> disk_stamp,
                                      uint64_t disk_hash) {
  if (!sqlite_db || filepath.empty()) return;

  const char *sql = "INSERT OR REPLACE INTO unsaved_files (filepath, contents, cursor_line, cursor_col, "
                    "disk_mtime, disk_size, disk_hash) "
                    "VALUES (?, ?, ?, ?, ?, ?, ?);";
  SqliteStmt stmt = SqliteStmt::Prepare((sqlite3*)sqlite_db, sql);
  if (stmt) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, contents.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, line);
    sqlite3_bind_int(stmt, 4, col);
    if (has_disk_record) {
      if (disk_stamp.has_value()) {
        sqlite3_bind_int64(stmt, 5, disk_stamp->mtime);
        sqlite3_bind_int64(stmt, 6, (int64_t)disk_stamp->size);
      } else {
        sqlite3_bind_int64(stmt, 5, -1);
        sqlite3_bind_int64(stmt, 6, 0);
      }
      sqlite3_bind_int64(stmt, 7, (int64_t)disk_hash);
    } else {
      sqlite3_bind_null(stmt, 5);
      sqlite3_bind_null(stmt, 6);
      sqlite3_bind_null(stmt, 7);
    }
    stmt.Step();
  }
}

void CrashRecovery::SaveDirtyBuffers(EditorController &controller) {
  if (!sqlite_db) return;

  for (size_t i = 0; i < controller.editors.size(); i++) {
    auto &ed = controller.editors[i];
    if (ed->is_dirty && !ed->file_target.filename.empty() && !ed->IsSpecialTab() && !ed->is_diff && !ed->review) {
      std::string content = ed->buffer.GetRange(ed->buffer.GetWholeRange());
      SaveBufferSnapshot(ed->file_target.filename, content, ed->cursor_a.line, ed->cursor_a.column,
                         true, ed->disk.stamp, ed->disk.hash);
    }
  }
}

void CrashRecovery::ClearBuffer(const std::string &filepath) {
  if (!sqlite_db || filepath.empty()) return;

  const char *sql = "DELETE FROM unsaved_files WHERE filepath = ?;";
  SqliteStmt stmt = SqliteStmt::Prepare((sqlite3*)sqlite_db, sql);
  if (stmt) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);
    stmt.Step();
  }
}

void CrashRecovery::ClearAllUnsaved() {
  if (!sqlite_db) return;
  sqlite3_exec((sqlite3*)sqlite_db, "DELETE FROM unsaved_files;", nullptr, nullptr, nullptr);
}

std::optional<CrashRecovery::UnsavedData> CrashRecovery::LoadBuffer(const std::string &filepath) {
  if (!sqlite_db || filepath.empty()) return std::nullopt;

  const char *sql = "SELECT filepath, contents, cursor_line, cursor_col, disk_mtime, disk_size, disk_hash FROM unsaved_files WHERE filepath = ?;";
  SqliteStmt stmt = SqliteStmt::Prepare((sqlite3*)sqlite_db, sql);
  std::optional<UnsavedData> result;

  if (stmt) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);

    if (stmt.Step() == SQLITE_ROW) {
      UnsavedData data;
      const unsigned char *path_text = sqlite3_column_text(stmt, 0);
      if (path_text) data.filepath = (const char *)path_text;

      const unsigned char *text = sqlite3_column_text(stmt, 1);
      if (text) data.contents = (const char *)text;

      data.cursor_line = sqlite3_column_int(stmt, 2);
      data.cursor_col = sqlite3_column_int(stmt, 3);

      if (sqlite3_column_type(stmt, 4) != SQLITE_NULL) {
        data.has_disk_record = true;
        int64_t mtime = sqlite3_column_int64(stmt, 4);
        if (mtime != -1) {
          uint64_t size = (uint64_t)sqlite3_column_int64(stmt, 5);
          data.disk_stamp = FS::FileStamp{.mtime = mtime, .size = size};
        } else {
          data.disk_stamp = std::nullopt;
        }
        data.disk_hash = (uint64_t)sqlite3_column_int64(stmt, 6);
      } else {
        data.has_disk_record = false;
      }
      result = data;
    }
  }

  return result;
}

std::vector<CrashRecovery::UnsavedData> CrashRecovery::GetUnsavedFiles() {
  std::vector<UnsavedData> list;
  if (!sqlite_db) return list;

  const char *sql = "SELECT filepath, contents, cursor_line, cursor_col, disk_mtime, disk_size, disk_hash FROM unsaved_files ORDER BY filepath ASC;";
  SqliteStmt stmt = SqliteStmt::Prepare((sqlite3*)sqlite_db, sql);
  if (stmt) {
    while (stmt.Step() == SQLITE_ROW) {
      UnsavedData data;
      const unsigned char *path_text = sqlite3_column_text(stmt, 0);
      if (path_text) data.filepath = (const char *)path_text;

      const unsigned char *text = sqlite3_column_text(stmt, 1);
      if (text) data.contents = (const char *)text;

      data.cursor_line = sqlite3_column_int(stmt, 2);
      data.cursor_col = sqlite3_column_int(stmt, 3);

      if (sqlite3_column_type(stmt, 4) != SQLITE_NULL) {
        data.has_disk_record = true;
        int64_t mtime = sqlite3_column_int64(stmt, 4);
        if (mtime != -1) {
          uint64_t size = (uint64_t)sqlite3_column_int64(stmt, 5);
          data.disk_stamp = FS::FileStamp{.mtime = mtime, .size = size};
        } else {
          data.disk_stamp = std::nullopt;
        }
        data.disk_hash = (uint64_t)sqlite3_column_int64(stmt, 6);
      } else {
        data.has_disk_record = false;
      }
      list.push_back(std::move(data));
    }
  }

  return list;
}

bool CrashRecovery::RecordHistory(const std::string &filepath, const std::string &contents, const std::string &summary) {
  if (!sqlite_db || filepath.empty()) return false;

  auto now = std::chrono::duration_cast<std::chrono::seconds>(
    std::chrono::system_clock::now().time_since_epoch()).count();

  const char *sql = "INSERT INTO file_history (filepath, timestamp, contents, change_summary) VALUES (?, ?, ?, ?);";
  SqliteStmt stmt = SqliteStmt::Prepare((sqlite3*)sqlite_db, sql);
  bool ok = false;
  if (stmt) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)now);
    sqlite3_bind_text(stmt, 3, contents.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, summary.c_str(), -1, SQLITE_TRANSIENT);
    if (stmt.Step() == SQLITE_DONE) {
      ok = true;
    } else {
      Doctor::LogError("RecordHistory step failed: %s", sqlite3_errmsg((sqlite3*)sqlite_db));
    }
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
  SqliteStmt stmt = SqliteStmt::Prepare((sqlite3*)sqlite_db, sql);
  if (stmt) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, limit > 0 ? limit : 50);

    while (stmt.Step() == SQLITE_ROW) {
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
  }

  return list;
}

std::optional<CrashRecovery::HistoryEntry> CrashRecovery::GetHistoryEntry(int64_t id) {
  if (!sqlite_db || id <= 0) return std::nullopt;

  const char *sql = "SELECT id, filepath, timestamp, contents, change_summary FROM file_history WHERE id = ?;";
  SqliteStmt stmt = SqliteStmt::Prepare((sqlite3*)sqlite_db, sql);
  std::optional<HistoryEntry> result;

  if (stmt) {
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)id);
    if (stmt.Step() == SQLITE_ROW) {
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
  SqliteStmt stmt = SqliteStmt::Prepare((sqlite3*)sqlite_db, sql);
  bool ok = false;
  if (stmt) {
    sqlite3_bind_text(stmt, 1, filepath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, filepath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, keep_count);
    if (stmt.Step() == SQLITE_DONE) {
      ok = true;
    }
  } else {
    Doctor::LogError("PruneHistory error: %s", sqlite3_errmsg((sqlite3*)sqlite_db));
  }
  return ok;
}

bool CrashRecovery::SetSessionState(const std::string &key, const std::string &value) {
  if (!sqlite_db || key.empty()) return false;

  const char *sql = "INSERT OR REPLACE INTO session_state (key, value) VALUES (?, ?);";
  SqliteStmt stmt = SqliteStmt::Prepare((sqlite3*)sqlite_db, sql);
  bool ok = false;
  if (stmt) {
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT);
    if (stmt.Step() == SQLITE_DONE) {
      ok = true;
    }
  }
  return ok;
}

std::optional<std::string> CrashRecovery::GetSessionState(const std::string &key) {
  if (!sqlite_db || key.empty()) return std::nullopt;

  const char *sql = "SELECT value FROM session_state WHERE key = ?;";
  SqliteStmt stmt = SqliteStmt::Prepare((sqlite3*)sqlite_db, sql);
  std::optional<std::string> result;
  if (stmt) {
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    if (stmt.Step() == SQLITE_ROW) {
      const unsigned char *val = sqlite3_column_text(stmt, 0);
      if (val) {
        result = (const char *)val;
      }
    }
  }
  return result;
}

bool CrashRecovery::RemoveSessionState(const std::string &key) {
  if (!sqlite_db || key.empty()) return false;

  const char *sql = "DELETE FROM session_state WHERE key = ?;";
  SqliteStmt stmt = SqliteStmt::Prepare((sqlite3*)sqlite_db, sql);
  bool ok = false;
  if (stmt) {
    sqlite3_bind_text(stmt, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    if (stmt.Step() == SQLITE_DONE) {
      ok = true;
    }
  }
  return ok;
}
