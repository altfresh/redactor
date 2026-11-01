#pragma once

#include "Basics/Types.hpp"
#include "Redactor/DockTree.hpp"
#include "Redactor/RedactorCommon.hpp"
#include "Redactor/SqliteStmt.hpp"
#include <string>
#include <vector>
#include <optional>
#include <unordered_map>
#include <cstdint>

struct RedactorWindow;

namespace Sessions {

struct EditorState {
  std::string filepath;
  int cursor_line = 0;
  int cursor_col = 0;
  float scroll_y = 0.0f;
  float scroll_x = 0.0f;
  bool is_table_view = false;
  std::vector<int> bookmarks;  // 0-based lines, ascending
};

struct TerminalState {
  std::string cwd;
  std::string title;
};

struct DockNodeState {
  uint64_t id = 0;
  DockSplitDirection split = DockSplitDirection::NONE;
  float ratio = 0.5f;
  std::vector<int> tabs; // Indices into editors array
  size_t active_tab_index = 0;
  std::vector<DockNodeState> children; // Up to 2 children for HORIZONTAL/VERTICAL splits
};

struct SessionData {
  std::string id;
  std::string name;
  std::string workspace_path;
  int64_t created_at = 0;
  int64_t updated_at = 0;

  // Window layout
  bool show_sidebar = true;
  bool show_sidebar_panel = true;
  bool show_term = false;
  float sidebar_width = 400.0f;
  float terminal_height = 300.0f;
  SidebarViewKind sidebar_view = SidebarViewKind::FILE_TREE;

  // Scaling / Zoom
  float font_scale = 1.0f;
  float terminal_font_scale = 1.0f;
  std::unordered_map<SidebarViewKind, float> sidebar_zoom;

  // Terminals
  std::vector<TerminalState> terminals;
  size_t active_terminal_idx = 0;

  // Editors & Dock
  std::vector<EditorState> editors;
  DockNodeState dock_root;
  uint64_t active_leaf_id = 1;
};

struct SessionHeader {
  std::string id;
  std::string name;
  std::string workspace_path;
  int64_t created_at = 0;
  int64_t updated_at = 0;
  std::string active_file;
  int tab_count = 0;
};

class SessionStorage {
public:
  SessionStorage();
  ~SessionStorage();

  SessionStorage(const SessionStorage &) = delete;
  SessionStorage &operator=(const SessionStorage &) = delete;
  SessionStorage(SessionStorage &&other) noexcept;
  SessionStorage &operator=(SessionStorage &&other) noexcept;

  bool Init(const std::string &project_root);
  bool InitWithDbPath(const std::string &explicit_db_path);
  void Close();

  bool SaveSession(const SessionData &session);
  std::optional<SessionData> LoadSession(const std::string &session_id);
  std::vector<SessionHeader> ListSessions(const std::string &workspace_path = "", int limit = 20);
  bool DeleteSession(const std::string &session_id);

  // Serialization helpers
  static std::string SerializeToJson(const SessionData &session);
  static std::optional<SessionData> DeserializeFromJson(const std::string &json_str);

private:
  std::string db_path;
  SqliteDb sqlite_db;
};

} // namespace Sessions
