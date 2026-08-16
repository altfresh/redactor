#pragma once

#include <string>
#include <vector>
#include <optional>

struct EditorController;
struct Editor;

struct CrashRecovery {
  std::string db_path;
  void *sqlite_db = nullptr;
  
  CrashRecovery();
  ~CrashRecovery();

  bool Init(const std::string &project_root);
  void SaveDirtyBuffers(EditorController &controller);
  void ClearBuffer(const std::string &filepath);
  
  struct UnsavedData {
    std::string contents;
    int cursor_line;
    int cursor_col;
  };
  
  std::optional<UnsavedData> LoadBuffer(const std::string &filepath);
};
