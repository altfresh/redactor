#include "test_common.hpp"
#include "Redactor/CrashRecovery.hpp"
#include "Basics/FS.hpp"
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>
#include <span>
#include <filesystem>

void test_crash_recovery()
{
  std::string test_db = "test_crash_recovery.db";
  std::remove(test_db.c_str());

  CrashRecovery cr;
  bool init_ok = cr.InitWithDbPath(test_db);
  assert(init_ok && "InitWithDbPath failed");

  // 1. Test SaveBufferSnapshot and LoadBuffer
  cr.SaveBufferSnapshot("src/main.cpp", "int main() { return 0; }", 10, 5);
  auto loaded1 = cr.LoadBuffer("src/main.cpp");
  assert(loaded1.has_value());
  assert(loaded1->filepath == "src/main.cpp");
  assert(loaded1->contents == "int main() { return 0; }");
  assert(loaded1->cursor_line == 10);
  assert(loaded1->cursor_col == 5);

  // 2. Test updating snapshot (INSERT OR REPLACE)
  cr.SaveBufferSnapshot("src/main.cpp", "int main() { return 1; }", 12, 8);
  auto loaded2 = cr.LoadBuffer("src/main.cpp");
  assert(loaded2.has_value());
  assert(loaded2->contents == "int main() { return 1; }");
  assert(loaded2->cursor_line == 12);
  assert(loaded2->cursor_col == 8);

  // 3. Test multiple unsaved files
  cr.SaveBufferSnapshot("include/header.hpp", "#pragma once", 1, 0);
  auto all_unsaved = cr.GetUnsavedFiles();
  assert(all_unsaved.size() == 2);

  // 4. Test ClearBuffer
  cr.ClearBuffer("src/main.cpp");
  assert(!cr.LoadBuffer("src/main.cpp").has_value());
  assert(cr.LoadBuffer("include/header.hpp").has_value());

  // 5. Test ClearAllUnsaved
  cr.ClearAllUnsaved();
  assert(cr.GetUnsavedFiles().empty());

  // 6. Test RecordHistory and GetHistory
  bool r1 = cr.RecordHistory("doc.txt", "v1 content", "Initial revision");
  bool r2 = cr.RecordHistory("doc.txt", "v2 content", "Second revision");
  bool r3 = cr.RecordHistory("doc.txt", "v3 content", "Third revision");
  assert(r1 && r2 && r3);

  auto history = cr.GetHistory("doc.txt");
  assert(history.size() == 3);
  assert(history[0].contents == "v3 content");
  assert(history[0].change_summary == "Third revision");
  assert(history[1].contents == "v2 content");
  assert(history[2].contents == "v1 content");

  // 7. Test GetHistoryEntry by ID
  int64_t v2_id = history[1].id;
  auto entry = cr.GetHistoryEntry(v2_id);
  assert(entry.has_value());
  assert(entry->id == v2_id);
  assert(entry->contents == "v2 content");

  // 8. Test PruneHistory
  bool prune_ok = cr.PruneHistory("doc.txt", 2);
  assert(prune_ok);
  auto pruned_history = cr.GetHistory("doc.txt");
  assert(pruned_history.size() == 2);
  assert(pruned_history[0].contents == "v3 content");
  assert(pruned_history[1].contents == "v2 content");

  // 9. Test SessionState
  bool s1 = cr.SetSessionState("active_tab", "2");
  bool s2 = cr.SetSessionState("sidebar_visible", "true");
  assert(s1 && s2);
  assert(cr.GetSessionState("active_tab") == "2");
  assert(cr.GetSessionState("sidebar_visible") == "true");
  assert(!cr.GetSessionState("nonexistent").has_value());

  bool s3 = cr.RemoveSessionState("active_tab");
  assert(s3);
  assert(!cr.GetSessionState("active_tab").has_value());
  assert(cr.GetSessionState("sidebar_visible") == "true");

  cr.Close();
  std::remove(test_db.c_str());
}
REGISTER_TEST(test_crash_recovery);

void test_fs_write_error_handling()
{
  // 1. Successful write
  std::string temp_test_file = (std::filesystem::temp_directory_path() / "redactor_fs_test.txt").string();
  std::string content = "Testing FS::WriteRawFile error handling and data integrity.";
  std::span<U8> span((U8*)content.data(), content.size());

  bool write_ok = FS::WriteRawFile(temp_test_file, span);
  assert(write_ok);

  auto read_back = FS::ReadRawFileString(temp_test_file);
  assert(read_back.has_value());
  assert(*read_back == content);

  std::filesystem::remove(temp_test_file);

  // 2. Writing to an invalid/non-existent directory path should safely return false without crashing
  std::string invalid_path = "/nonexistent_dir_12345/sub_folder/file.txt";
  bool invalid_write = FS::WriteRawFile(invalid_path, span);
  assert(!invalid_write);
}
REGISTER_TEST(test_fs_write_error_handling);
