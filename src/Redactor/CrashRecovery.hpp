#pragma once

#include "Basics/FS.hpp"
#include "Redactor/SqliteStmt.hpp"
#include <string>
#include <vector>
#include <optional>
#include <cstdint>

struct EditorController;
struct Editor;

struct CrashRecovery {
  std::string db_path;
  SqliteDb sqlite_db;
  
  CrashRecovery();
  ~CrashRecovery();

  bool Init(const std::string &project_root);
  bool InitWithDbPath(const std::string &explicit_db_path);
  void Close();

  // 1. Unsaved buffer tracking (crash recovery)
  void SaveDirtyBuffers(EditorController &controller);
  void SaveBufferSnapshot(const std::string &filepath, const std::string &contents, int line, int col,
                          bool has_disk_record = false,
                          std::optional<FS::FileStamp> disk_stamp = std::nullopt,
                          uint64_t disk_hash = 0);
  void ClearBuffer(const std::string &filepath);
  void ClearAllUnsaved();
  
  struct UnsavedData {
    std::string filepath;
    std::string contents;
    int cursor_line = 0;
    int cursor_col = 0;
    bool has_disk_record = false;
    std::optional<FS::FileStamp> disk_stamp = std::nullopt;
    uint64_t disk_hash = 0;
  };
  
  std::optional<UnsavedData> LoadBuffer(const std::string &filepath);
  std::vector<UnsavedData> GetUnsavedFiles();

  // 2. File history snapshots (revision history over time)
  struct HistoryEntry {
    int64_t id = 0;
    std::string filepath;
    int64_t timestamp = 0;
    std::string contents;
    std::string change_summary;
  };

  bool RecordHistory(const std::string &filepath, const std::string &contents, const std::string &summary = "");
  std::vector<HistoryEntry> GetHistory(const std::string &filepath, int limit = 50);
  std::optional<HistoryEntry> GetHistoryEntry(int64_t id);
  bool PruneHistory(const std::string &filepath, int keep_count = 50);

  // 3. Session state persistence (open tabs, selected tab, etc.)
  bool SetSessionState(const std::string &key, const std::string &value);
  std::optional<std::string> GetSessionState(const std::string &key);
  bool RemoveSessionState(const std::string &key);
};
