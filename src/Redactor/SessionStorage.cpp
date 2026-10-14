#include "SessionStorage.hpp"
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/FS.hpp"
#include "cJSON.h"
#include "sqlite3.h"
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>

// Outside the namespace: RedactorCommon.hpp declares it globally, for the activity bar and Settings too.
const char *SidebarKindToString(SidebarViewKind kind) {
  switch (kind) {
    case SidebarViewKind::HOME: return "home";
    case SidebarViewKind::FILE_TREE: return "file_tree";
    case SidebarViewKind::GIT: return "git";
    case SidebarViewKind::DOCTOR: return "doctor";
    case SidebarViewKind::EXTENSIONS: return "extensions";
    case SidebarViewKind::SEARCH: return "search";
    case SidebarViewKind::SQLITE: return "sqlite";
    case SidebarViewKind::DEBUGGER: return "debugger";
    case SidebarViewKind::AGENT: return "agent";
    case SidebarViewKind::OUTLINE: return "outline";
    case SidebarViewKind::PULLS: return "pulls";
    case SidebarViewKind::SETTINGS: return "settings";
    case SidebarViewKind::PLUGIN_PANEL: return "file_tree"; // plugin panels aren't restored
  }
  return "file_tree";
}

namespace Sessions {


static SidebarViewKind StringToSidebarKind(const std::string &str) {
  if (str == "home") return SidebarViewKind::HOME;
  if (str == "file_tree") return SidebarViewKind::FILE_TREE;
  if (str == "git") return SidebarViewKind::GIT;
  if (str == "doctor") return SidebarViewKind::DOCTOR;
  if (str == "extensions") return SidebarViewKind::EXTENSIONS;
  if (str == "search") return SidebarViewKind::SEARCH;
  if (str == "sqlite") return SidebarViewKind::SQLITE;
  if (str == "debugger") return SidebarViewKind::DEBUGGER;
  if (str == "agent") return SidebarViewKind::AGENT;
  if (str == "outline") return SidebarViewKind::OUTLINE;
  if (str == "pulls") return SidebarViewKind::PULLS;
  if (str == "settings") return SidebarViewKind::SETTINGS;
  return SidebarViewKind::FILE_TREE;
}

static const char *SplitDirectionToString(DockSplitDirection dir) {
  switch (dir) {
    case DockSplitDirection::HORIZONTAL: return "horizontal";
    case DockSplitDirection::VERTICAL: return "vertical";
    case DockSplitDirection::NONE: return "none";
  }
  return "none";
}

static DockSplitDirection StringToSplitDirection(const std::string &str) {
  if (str == "horizontal") return DockSplitDirection::HORIZONTAL;
  if (str == "vertical") return DockSplitDirection::VERTICAL;
  return DockSplitDirection::NONE;
}

// -------------------------------------------------------------
// cJSON Serialization
// -------------------------------------------------------------
static cJSON *DockNodeToJson(const DockNodeState &node) {
  cJSON *obj = cJSON_CreateObject();
  cJSON_AddNumberToObject(obj, "id", (double)node.id);
  cJSON_AddStringToObject(obj, "split", SplitDirectionToString(node.split));
  cJSON_AddNumberToObject(obj, "ratio", (double)node.ratio);
  cJSON_AddNumberToObject(obj, "active_tab_index", (double)node.active_tab_index);

  cJSON *tabs_arr = cJSON_AddArrayToObject(obj, "tabs");
  for (int t : node.tabs) {
    cJSON_AddItemToArray(tabs_arr, cJSON_CreateNumber(t));
  }

  if (!node.children.empty()) {
    cJSON *children_arr = cJSON_AddArrayToObject(obj, "children");
    for (const auto &child : node.children) {
      cJSON_AddItemToArray(children_arr, DockNodeToJson(child));
    }
  }

  return obj;
}

static DockNodeState JsonToDockNode(cJSON *obj) {
  DockNodeState state;
  if (!obj) return state;

  cJSON *id_item = cJSON_GetObjectItem(obj, "id");
  if (id_item && cJSON_IsNumber(id_item)) state.id = (uint64_t)id_item->valuedouble;

  cJSON *split_item = cJSON_GetObjectItem(obj, "split");
  if (split_item && cJSON_IsString(split_item)) {
    state.split = StringToSplitDirection(split_item->valuestring);
  }

  cJSON *ratio_item = cJSON_GetObjectItem(obj, "ratio");
  if (ratio_item && cJSON_IsNumber(ratio_item)) state.ratio = (float)ratio_item->valuedouble;

  cJSON *active_tab_item = cJSON_GetObjectItem(obj, "active_tab_index");
  if (active_tab_item && cJSON_IsNumber(active_tab_item)) {
    state.active_tab_index = (size_t)active_tab_item->valuedouble;
  }

  cJSON *tabs_arr = cJSON_GetObjectItem(obj, "tabs");
  if (tabs_arr && cJSON_IsArray(tabs_arr)) {
    cJSON *t_item = nullptr;
    cJSON_ArrayForEach(t_item, tabs_arr) {
      if (cJSON_IsNumber(t_item)) {
        state.tabs.push_back((int)t_item->valuedouble);
      }
    }
  }

  cJSON *children_arr = cJSON_GetObjectItem(obj, "children");
  if (children_arr && cJSON_IsArray(children_arr)) {
    cJSON *child_item = nullptr;
    cJSON_ArrayForEach(child_item, children_arr) {
      state.children.push_back(JsonToDockNode(child_item));
    }
  }

  return state;
}

std::string SessionStorage::SerializeToJson(const SessionData &session) {
  cJSON *root = cJSON_CreateObject();
  cJSON_AddNumberToObject(root, "version", 1);
  cJSON_AddStringToObject(root, "id", session.id.c_str());
  cJSON_AddStringToObject(root, "name", session.name.c_str());
  cJSON_AddStringToObject(root, "workspace_path", session.workspace_path.c_str());
  cJSON_AddNumberToObject(root, "created_at", (double)session.created_at);
  cJSON_AddNumberToObject(root, "updated_at", (double)session.updated_at);
  cJSON_AddNumberToObject(root, "active_leaf_id", (double)session.active_leaf_id);

  // Layout
  cJSON *layout = cJSON_AddObjectToObject(root, "layout");
  cJSON_AddBoolToObject(layout, "show_sidebar", session.show_sidebar);
  cJSON_AddBoolToObject(layout, "show_sidebar_panel", session.show_sidebar_panel);
  cJSON_AddBoolToObject(layout, "show_term", session.show_term);
  cJSON_AddNumberToObject(layout, "sidebar_width", (double)session.sidebar_width);
  cJSON_AddNumberToObject(layout, "terminal_height", (double)session.terminal_height);
  cJSON_AddStringToObject(layout, "sidebar_view", ::SidebarKindToString(session.sidebar_view));

  // Zoom
  cJSON *zoom = cJSON_AddObjectToObject(root, "zoom");
  cJSON_AddNumberToObject(zoom, "font_scale", (double)session.font_scale);
  cJSON_AddNumberToObject(zoom, "terminal_font_scale", (double)session.terminal_font_scale);
  cJSON *sb_zoom = cJSON_AddObjectToObject(zoom, "sidebar_zoom");
  for (const auto &[kind, val] : session.sidebar_zoom) {
    cJSON_AddNumberToObject(sb_zoom, ::SidebarKindToString(kind), (double)val);
  }

  // Terminals
  cJSON *terms_arr = cJSON_AddArrayToObject(root, "terminals");
  for (const auto &term : session.terminals) {
    cJSON *t_obj = cJSON_CreateObject();
    cJSON_AddStringToObject(t_obj, "cwd", term.cwd.c_str());
    cJSON_AddStringToObject(t_obj, "title", term.title.c_str());
    cJSON_AddItemToArray(terms_arr, t_obj);
  }
  cJSON_AddNumberToObject(root, "active_terminal_idx", (double)session.active_terminal_idx);

  // Editors
  cJSON *eds_arr = cJSON_AddArrayToObject(root, "editors");
  for (const auto &ed : session.editors) {
    cJSON *e_obj = cJSON_CreateObject();
    cJSON_AddStringToObject(e_obj, "filepath", ed.filepath.c_str());
    cJSON_AddNumberToObject(e_obj, "cursor_line", ed.cursor_line);
    cJSON_AddNumberToObject(e_obj, "cursor_col", ed.cursor_col);
    cJSON_AddNumberToObject(e_obj, "scroll_y", (double)ed.scroll_y);
    cJSON_AddNumberToObject(e_obj, "scroll_x", (double)ed.scroll_x);
    cJSON_AddBoolToObject(e_obj, "is_table_view", ed.is_table_view);
    cJSON_AddBoolToObject(e_obj, "is_preview", ed.is_preview);
    cJSON_AddItemToArray(eds_arr, e_obj);
  }

  // Dock Tree
  cJSON_AddItemToObject(root, "dock_tree", DockNodeToJson(session.dock_root));

  char *rendered = cJSON_PrintUnformatted(root);
  std::string result = rendered ? rendered : "";
  if (rendered) cJSON_free(rendered);
  cJSON_Delete(root);

  return result;
}

std::optional<SessionData> SessionStorage::DeserializeFromJson(const std::string &json_str) {
  if (json_str.empty()) return std::nullopt;

  cJSON *root = cJSON_ParseWithLength(json_str.data(), json_str.size());
  if (!root) return std::nullopt;

  SessionData session;

  cJSON *id_item = cJSON_GetObjectItem(root, "id");
  if (id_item && cJSON_IsString(id_item)) session.id = id_item->valuestring;

  cJSON *name_item = cJSON_GetObjectItem(root, "name");
  if (name_item && cJSON_IsString(name_item)) session.name = name_item->valuestring;

  cJSON *ws_item = cJSON_GetObjectItem(root, "workspace_path");
  if (ws_item && cJSON_IsString(ws_item)) session.workspace_path = ws_item->valuestring;

  cJSON *cat_item = cJSON_GetObjectItem(root, "created_at");
  if (cat_item && cJSON_IsNumber(cat_item)) session.created_at = (int64_t)cat_item->valuedouble;

  cJSON *uat_item = cJSON_GetObjectItem(root, "updated_at");
  if (uat_item && cJSON_IsNumber(uat_item)) session.updated_at = (int64_t)uat_item->valuedouble;

  cJSON *leaf_item = cJSON_GetObjectItem(root, "active_leaf_id");
  if (leaf_item && cJSON_IsNumber(leaf_item)) session.active_leaf_id = (uint64_t)leaf_item->valuedouble;

  // Layout
  cJSON *layout = cJSON_GetObjectItem(root, "layout");
  if (layout) {
    cJSON *sb_show = cJSON_GetObjectItem(layout, "show_sidebar");
    if (sb_show && cJSON_IsBool(sb_show)) session.show_sidebar = cJSON_IsTrue(sb_show);

    cJSON *sbp_show = cJSON_GetObjectItem(layout, "show_sidebar_panel");
    if (sbp_show && cJSON_IsBool(sbp_show)) session.show_sidebar_panel = cJSON_IsTrue(sbp_show);

    cJSON *term_show = cJSON_GetObjectItem(layout, "show_term");
    if (term_show && cJSON_IsBool(term_show)) session.show_term = cJSON_IsTrue(term_show);

    cJSON *sb_w = cJSON_GetObjectItem(layout, "sidebar_width");
    if (sb_w && cJSON_IsNumber(sb_w)) session.sidebar_width = (float)sb_w->valuedouble;

    cJSON *t_h = cJSON_GetObjectItem(layout, "terminal_height");
    if (t_h && cJSON_IsNumber(t_h)) session.terminal_height = (float)t_h->valuedouble;

    cJSON *sb_view = cJSON_GetObjectItem(layout, "sidebar_view");
    if (sb_view && cJSON_IsString(sb_view)) session.sidebar_view = StringToSidebarKind(sb_view->valuestring);
  }

  // Zoom
  cJSON *zoom = cJSON_GetObjectItem(root, "zoom");
  if (zoom) {
    cJSON *fs = cJSON_GetObjectItem(zoom, "font_scale");
    if (fs && cJSON_IsNumber(fs)) session.font_scale = (float)fs->valuedouble;

    cJSON *tfs = cJSON_GetObjectItem(zoom, "terminal_font_scale");
    if (tfs && cJSON_IsNumber(tfs)) session.terminal_font_scale = (float)tfs->valuedouble;

    cJSON *sb_zoom = cJSON_GetObjectItem(zoom, "sidebar_zoom");
    if (sb_zoom && cJSON_IsObject(sb_zoom)) {
      cJSON *entry = nullptr;
      cJSON_ArrayForEach(entry, sb_zoom) {
        if (cJSON_IsNumber(entry) && entry->string) {
          session.sidebar_zoom[StringToSidebarKind(entry->string)] = (float)entry->valuedouble;
        }
      }
    }
  }

  // Terminals
  cJSON *terms_arr = cJSON_GetObjectItem(root, "terminals");
  if (terms_arr && cJSON_IsArray(terms_arr)) {
    cJSON *t_item = nullptr;
    cJSON_ArrayForEach(t_item, terms_arr) {
      TerminalState ts;
      cJSON *cwd_item = cJSON_GetObjectItem(t_item, "cwd");
      if (cwd_item && cJSON_IsString(cwd_item)) ts.cwd = cwd_item->valuestring;
      cJSON *title_item = cJSON_GetObjectItem(t_item, "title");
      if (title_item && cJSON_IsString(title_item)) ts.title = title_item->valuestring;
      session.terminals.push_back(std::move(ts));
    }
  }

  cJSON *act_term = cJSON_GetObjectItem(root, "active_terminal_idx");
  if (act_term && cJSON_IsNumber(act_term)) session.active_terminal_idx = (size_t)act_term->valuedouble;

  // Editors
  cJSON *eds_arr = cJSON_GetObjectItem(root, "editors");
  if (eds_arr && cJSON_IsArray(eds_arr)) {
    cJSON *e_item = nullptr;
    cJSON_ArrayForEach(e_item, eds_arr) {
      EditorState es;
      cJSON *fp = cJSON_GetObjectItem(e_item, "filepath");
      if (fp && cJSON_IsString(fp)) es.filepath = fp->valuestring;
      cJSON *cl = cJSON_GetObjectItem(e_item, "cursor_line");
      if (cl && cJSON_IsNumber(cl)) es.cursor_line = (int)cl->valuedouble;
      cJSON *cc = cJSON_GetObjectItem(e_item, "cursor_col");
      if (cc && cJSON_IsNumber(cc)) es.cursor_col = (int)cc->valuedouble;
      cJSON *sy = cJSON_GetObjectItem(e_item, "scroll_y");
      if (sy && cJSON_IsNumber(sy)) es.scroll_y = (float)sy->valuedouble;
      cJSON *sx = cJSON_GetObjectItem(e_item, "scroll_x");
      if (sx && cJSON_IsNumber(sx)) es.scroll_x = (float)sx->valuedouble;
      cJSON *itv = cJSON_GetObjectItem(e_item, "is_table_view");
      if (itv && cJSON_IsBool(itv)) es.is_table_view = cJSON_IsTrue(itv);
      cJSON *ip = cJSON_GetObjectItem(e_item, "is_preview");
      if (ip && cJSON_IsBool(ip)) es.is_preview = cJSON_IsTrue(ip);
      session.editors.push_back(std::move(es));
    }
  }

  // Dock Tree
  cJSON *dt_item = cJSON_GetObjectItem(root, "dock_tree");
  if (dt_item) {
    session.dock_root = JsonToDockNode(dt_item);
  }

  cJSON_Delete(root);
  return session;
}

// -------------------------------------------------------------
// SessionStorage Implementation
// -------------------------------------------------------------
SessionStorage::SessionStorage() = default;

SessionStorage::~SessionStorage() {
  Close();
}

SessionStorage::SessionStorage(SessionStorage &&other) noexcept
    : db_path(std::move(other.db_path)), sqlite_db(other.sqlite_db) {
  other.sqlite_db = nullptr;
}

SessionStorage &SessionStorage::operator=(SessionStorage &&other) noexcept {
  if (this != &other) {
    Close();
    db_path = std::move(other.db_path);
    sqlite_db = other.sqlite_db;
    other.sqlite_db = nullptr;
  }
  return *this;
}

void SessionStorage::Close() {
  if (sqlite_db) {
    sqlite3_close((sqlite3*)sqlite_db);
    sqlite_db = nullptr;
  }
}

bool SessionStorage::Init(const std::string &project_root) {
  if (project_root.empty()) return false;
  // Ensure .redactor directory exists if applicable
  std::string redactor_dir = project_root + "/.redactor";
  std::error_code ec;
  std::filesystem::create_directories(redactor_dir, ec);
  return InitWithDbPath(redactor_dir + "/sessions.db");
}

bool SessionStorage::InitWithDbPath(const std::string &explicit_db_path) {
  if (explicit_db_path.empty()) return false;
  Close();

  db_path = explicit_db_path;
  int rc = sqlite3_open(db_path.c_str(), (sqlite3**)&sqlite_db);
  if (rc != SQLITE_OK) {
    Doctor::LogError("Cannot open sessions DB: %s", sqlite3_errmsg((sqlite3*)sqlite_db));
    sqlite_db = nullptr;
    return false;
  }

  const char *sql =
    "CREATE TABLE IF NOT EXISTS sessions ("
    "  id TEXT PRIMARY KEY,"
    "  name TEXT NOT NULL,"
    "  workspace_path TEXT NOT NULL,"
    "  created_at INTEGER NOT NULL,"
    "  updated_at INTEGER NOT NULL,"
    "  active_file TEXT,"
    "  tab_count INTEGER NOT NULL,"
    "  state_json TEXT NOT NULL"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_sessions_ws ON sessions(workspace_path, updated_at DESC);";

  char *err_msg = nullptr;
  rc = sqlite3_exec((sqlite3*)sqlite_db, sql, nullptr, nullptr, &err_msg);
  if (rc != SQLITE_OK) {
    Doctor::LogError("Failed to initialize sessions schema: %s", err_msg ? err_msg : "unknown error");
    sqlite3_free(err_msg);
    Close();
    return false;
  }

  return true;
}

bool SessionStorage::SaveSession(const SessionData &session) {
  if (!sqlite_db) return false;

  std::string json_payload = SerializeToJson(session);
  std::string active_file = "";
  if (!session.editors.empty()) {
    active_file = session.editors[0].filepath;
  }
  int tab_count = (int)session.editors.size();

  const char *sql =
    "INSERT OR REPLACE INTO sessions (id, name, workspace_path, created_at, updated_at, active_file, tab_count, state_json) "
    "VALUES (?, ?, ?, ?, ?, ?, ?, ?);";

  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }

  sqlite3_bind_text(stmt, 1, session.id.c_str(), -1, SQLITE_STATIC);
  sqlite3_bind_text(stmt, 2, session.name.c_str(), -1, SQLITE_STATIC);
  sqlite3_bind_text(stmt, 3, session.workspace_path.c_str(), -1, SQLITE_STATIC);
  sqlite3_bind_int64(stmt, 4, session.created_at);
  sqlite3_bind_int64(stmt, 5, session.updated_at);
  sqlite3_bind_text(stmt, 6, active_file.c_str(), -1, SQLITE_STATIC);
  sqlite3_bind_int(stmt, 7, tab_count);
  sqlite3_bind_text(stmt, 8, json_payload.c_str(), -1, SQLITE_STATIC);

  int rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  return (rc == SQLITE_DONE);
}

std::optional<SessionData> SessionStorage::LoadSession(const std::string &session_id) {
  if (!sqlite_db || session_id.empty()) return std::nullopt;

  const char *sql = "SELECT state_json FROM sessions WHERE id = ?;";
  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return std::nullopt;
  }

  sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
  std::optional<SessionData> result = std::nullopt;

  if (sqlite3_step(stmt) == SQLITE_ROW) {
    const unsigned char *json_text = sqlite3_column_text(stmt, 0);
    if (json_text) {
      result = DeserializeFromJson((const char*)json_text);
    }
  }

  sqlite3_finalize(stmt);
  return result;
}

std::vector<SessionHeader> SessionStorage::ListSessions(const std::string &workspace_path, int limit) {
  std::vector<SessionHeader> list;
  if (!sqlite_db) return list;

  std::string sql;
  bool filter_ws = !workspace_path.empty();
  if (filter_ws) {
    sql = "SELECT id, name, workspace_path, created_at, updated_at, active_file, tab_count FROM sessions "
          "WHERE workspace_path = ? ORDER BY updated_at DESC LIMIT ?;";
  } else {
    sql = "SELECT id, name, workspace_path, created_at, updated_at, active_file, tab_count FROM sessions "
          "ORDER BY updated_at DESC LIMIT ?;";
  }

  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
    return list;
  }

  int bind_idx = 1;
  if (filter_ws) {
    sqlite3_bind_text(stmt, bind_idx++, workspace_path.c_str(), -1, SQLITE_STATIC);
  }
  sqlite3_bind_int(stmt, bind_idx++, limit);

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    SessionHeader h;
    const unsigned char *id = sqlite3_column_text(stmt, 0);
    const unsigned char *name = sqlite3_column_text(stmt, 1);
    const unsigned char *ws = sqlite3_column_text(stmt, 2);
    h.created_at = sqlite3_column_int64(stmt, 3);
    h.updated_at = sqlite3_column_int64(stmt, 4);
    const unsigned char *af = sqlite3_column_text(stmt, 5);
    h.tab_count = sqlite3_column_int(stmt, 6);

    if (id) h.id = (const char*)id;
    if (name) h.name = (const char*)name;
    if (ws) h.workspace_path = (const char*)ws;
    if (af) h.active_file = (const char*)af;
    list.push_back(std::move(h));
  }

  sqlite3_finalize(stmt);
  return list;
}

bool SessionStorage::DeleteSession(const std::string &session_id) {
  if (!sqlite_db || session_id.empty()) return false;

  const char *sql = "DELETE FROM sessions WHERE id = ?;";
  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2((sqlite3*)sqlite_db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
    return false;
  }

  sqlite3_bind_text(stmt, 1, session_id.c_str(), -1, SQLITE_STATIC);
  int rc = sqlite3_step(stmt);
  sqlite3_finalize(stmt);
  return (rc == SQLITE_DONE);
}

} // namespace Sessions
