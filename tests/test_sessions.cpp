#include "test_common.hpp"
#include "Redactor/SessionStorage.hpp"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <iostream>

void test_session_serialization()
{
  Sessions::SessionData session;
  session.id = "test-session-123";
  session.name = "My Test Workspace";
  session.workspace_path = "/path/to/project";
  session.created_at = 1700000000;
  session.updated_at = 1700001000;

  session.show_sidebar = true;
  session.show_sidebar_panel = false;
  session.show_term = true;
  session.sidebar_width = 350.0f;
  session.terminal_height = 250.0f;
  session.sidebar_view = SidebarViewKind::GIT;

  session.font_scale = 1.25f;
  session.terminal_font_scale = 0.9f;
  session.sidebar_zoom[SidebarViewKind::GIT] = 1.1f;
  session.sidebar_zoom[SidebarViewKind::FILE_TREE] = 0.95f;

  Sessions::TerminalState term1;
  term1.cwd = "/path/to/project/src";
  term1.title = "Terminal 1";
  session.terminals.push_back(term1);

  Sessions::EditorState ed1;
  ed1.filepath = "src/main.cpp";
  ed1.cursor_line = 42;
  ed1.cursor_col = 15;
  ed1.scroll_y = 120.0f;
  ed1.scroll_x = 0.0f;
  ed1.is_table_view = false;
  ed1.is_preview = false;
  session.editors.push_back(ed1);

  Sessions::EditorState ed2;
  ed2.filepath = "data/stats.csv";
  ed2.cursor_line = 5;
  ed2.cursor_col = 2;
  ed2.scroll_y = 0.0f;
  ed2.scroll_x = 10.0f;
  ed2.is_table_view = true;
  ed2.is_preview = false;
  session.editors.push_back(ed2);

  // Dock hierarchy with horizontal split
  session.dock_root.id = 1;
  session.dock_root.split = DockSplitDirection::HORIZONTAL;
  session.dock_root.ratio = 0.6f;

  Sessions::DockNodeState child1;
  child1.id = 2;
  child1.split = DockSplitDirection::NONE;
  child1.tabs = {0};
  child1.active_tab_index = 0;

  Sessions::DockNodeState child2;
  child2.id = 3;
  child2.split = DockSplitDirection::NONE;
  child2.tabs = {1};
  child2.active_tab_index = 0;

  session.dock_root.children.push_back(child1);
  session.dock_root.children.push_back(child2);
  session.active_leaf_id = 2;

  // 1. Serialize to JSON
  std::string json_str = Sessions::SessionStorage::SerializeToJson(session);
  assert(!json_str.empty());

  // 2. Deserialize back
  auto restored = Sessions::SessionStorage::DeserializeFromJson(json_str);
  assert(restored.has_value());

  assert(restored->id == session.id);
  assert(restored->name == session.name);
  assert(restored->workspace_path == session.workspace_path);
  assert(restored->show_sidebar == session.show_sidebar);
  assert(restored->show_sidebar_panel == session.show_sidebar_panel);
  assert(restored->show_term == session.show_term);
  assert(restored->sidebar_width == session.sidebar_width);
  assert(restored->terminal_height == session.terminal_height);
  assert(restored->sidebar_view == SidebarViewKind::GIT);

  assert(restored->font_scale == session.font_scale);
  assert(restored->terminal_font_scale == session.terminal_font_scale);
  assert(restored->sidebar_zoom.size() == 2);
  assert(restored->sidebar_zoom[SidebarViewKind::GIT] == 1.1f);

  assert(restored->terminals.size() == 1);
  assert(restored->terminals[0].cwd == "/path/to/project/src");
  assert(restored->terminals[0].title == "Terminal 1");

  assert(restored->editors.size() == 2);
  assert(restored->editors[0].filepath == "src/main.cpp");
  assert(restored->editors[0].cursor_line == 42);
  assert(restored->editors[0].cursor_col == 15);
  assert(!restored->editors[0].is_table_view);

  assert(restored->editors[1].filepath == "data/stats.csv");
  assert(restored->editors[1].is_table_view);

  assert(restored->dock_root.split == DockSplitDirection::HORIZONTAL);
  assert(restored->dock_root.ratio == 0.6f);
  assert(restored->dock_root.children.size() == 2);
  assert(restored->dock_root.children[0].tabs.size() == 1);
  assert(restored->dock_root.children[0].tabs[0] == 0);
  assert(restored->dock_root.children[1].tabs.size() == 1);
  assert(restored->dock_root.children[1].tabs[0] == 1);
}
REGISTER_TEST(test_session_serialization);

void test_session_sqlite_storage()
{
  std::string test_db = "test_sessions.db";
  std::remove(test_db.c_str());

  Sessions::SessionStorage storage;
  bool ok = storage.InitWithDbPath(test_db);
  assert(ok && "InitWithDbPath failed for SessionStorage");

  // Save session 1
  Sessions::SessionData s1;
  s1.id = "s-001";
  s1.name = "Morning session";
  s1.workspace_path = "/work/alpha";
  s1.created_at = 1000;
  s1.updated_at = 1100;
  Sessions::EditorState e1;
  e1.filepath = "/work/alpha/file1.cpp";
  s1.editors.push_back(e1);
  assert(storage.SaveSession(s1));

  // Save session 2 (same workspace, newer)
  Sessions::SessionData s2;
  s2.id = "s-002";
  s2.name = "Afternoon session";
  s2.workspace_path = "/work/alpha";
  s2.created_at = 1200;
  s2.updated_at = 1300;
  Sessions::EditorState e2;
  e2.filepath = "/work/alpha/file2.cpp";
  s2.editors.push_back(e2);
  assert(storage.SaveSession(s2));

  // Save session 3 (different workspace)
  Sessions::SessionData s3;
  s3.id = "s-003";
  s3.name = "Beta project session";
  s3.workspace_path = "/work/beta";
  s3.created_at = 1400;
  s3.updated_at = 1500;
  assert(storage.SaveSession(s3));

  // List sessions for /work/alpha (should return 2, sorted by updated_at DESC)
  auto alpha_sessions = storage.ListSessions("/work/alpha");
  assert(alpha_sessions.size() == 2);
  assert(alpha_sessions[0].id == "s-002");
  assert(alpha_sessions[0].name == "Afternoon session");
  assert(alpha_sessions[0].active_file == "/work/alpha/file2.cpp");
  assert(alpha_sessions[0].tab_count == 1);
  assert(alpha_sessions[1].id == "s-001");

  // List all sessions without workspace filter (should return 3, newest first)
  auto all_sessions = storage.ListSessions();
  assert(all_sessions.size() == 3);
  assert(all_sessions[0].id == "s-003");
  assert(all_sessions[1].id == "s-002");
  assert(all_sessions[2].id == "s-001");

  // Load session 2
  auto loaded_s2 = storage.LoadSession("s-002");
  assert(loaded_s2.has_value());
  assert(loaded_s2->id == "s-002");
  assert(loaded_s2->name == "Afternoon session");
  assert(loaded_s2->editors.size() == 1);
  assert(loaded_s2->editors[0].filepath == "/work/alpha/file2.cpp");

  // Delete session 2
  assert(storage.DeleteSession("s-002"));
  assert(!storage.LoadSession("s-002").has_value());

  auto alpha_after_del = storage.ListSessions("/work/alpha");
  assert(alpha_after_del.size() == 1);
  assert(alpha_after_del[0].id == "s-001");

  storage.Close();
  std::remove(test_db.c_str());
}
REGISTER_TEST(test_session_sqlite_storage);

void test_session_outline_sidebar()
{
  Sessions::SessionData session;
  session.id = "outline-session";
  session.sidebar_view = SidebarViewKind::OUTLINE;
  session.sidebar_zoom[SidebarViewKind::OUTLINE] = 1.2f;

  std::string json_str = Sessions::SessionStorage::SerializeToJson(session);
  assert(json_str.find("\"sidebar_view\":\"outline\"") != std::string::npos);

  auto restored = Sessions::SessionStorage::DeserializeFromJson(json_str);
  assert(restored.has_value());
  assert(restored->sidebar_view == SidebarViewKind::OUTLINE);
  assert(restored->sidebar_zoom[SidebarViewKind::OUTLINE] == 1.2f);
}
REGISTER_TEST(test_session_outline_sidebar);
