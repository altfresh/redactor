#include "test_common.hpp"
#include "Redactor/CrashRecovery.hpp"
#include "Redactor/EditorController.hpp"
#include "TextEngine/Editor.hpp"
#include "Services/LspService.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Basics/FS.hpp"
#include <cassert>
#include <cstdio>
#include <fstream>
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

// Lockfiles that hold an auth token go through WritePrivateFile and
// CreatePrivateDir: other users on the machine must not be able to read them.
void test_fs_private_file_and_dir()
{
#ifndef _WIN32
  namespace fs = std::filesystem;
  fs::path root = fs::temp_directory_path() / "redactor_fs_private_test";
  fs::remove_all(root);
  fs::path dir = root / "server";
  fs::create_directories(dir);
  fs::permissions(dir, fs::perms(0755), fs::perm_options::replace);

  // An existing world-readable folder is narrowed to its owner.
  assert(FS::Local::CreatePrivateDir(dir.string()));
  assert((fs::status(dir).permissions() & fs::perms::all) == fs::perms::owner_all);

  // A new file, and an existing 0644 one being replaced, both end up 0600.
  std::string token = "{\"authToken\":\"secret\"}";
  std::span<const U8> span((const U8 *)token.data(), token.size());
  fs::path lock = dir / "1234.lock";
  assert(FS::Local::WritePrivateFile(lock.string(), span));
  auto owner_rw = fs::perms::owner_read | fs::perms::owner_write;
  assert((fs::status(lock).permissions() & fs::perms::all) == owner_rw);
  assert(FS::ReadRawFileString(lock.string()) == token);

  fs::permissions(lock, fs::perms(0644), fs::perm_options::replace);
  assert(FS::Local::WritePrivateFile(lock.string(), span));
  assert((fs::status(lock).permissions() & fs::perms::all) == owner_rw);

  // No temporary files are left beside it.
  int entries = 0;
  for (auto &e : fs::directory_iterator(dir)) { (void)e; entries++; }
  assert(entries == 1);

  fs::remove_all(root);
#endif
}
REGISTER_TEST(test_fs_private_file_and_dir);

void test_crash_recovery_disk_change_detection()
{
  namespace fs = std::filesystem;
  fs::path temp_dir = fs::temp_directory_path() / "redactor_crash_disk_test";
  fs::remove_all(temp_dir);
  fs::create_directories(temp_dir);

  std::string test_db = (temp_dir / "crash_test.db").string();
  fs::path file_changed = temp_dir / "changed.txt";
  fs::path file_clean = temp_dir / "clean.txt";
  fs::path file_deleted = temp_dir / "deleted.txt";

  auto write_file = [](const fs::path &p, const std::string &txt) {
    std::ofstream(p, std::ios::binary | std::ios::trunc) << txt;
  };

  write_file(file_changed, "original changed\n");
  write_file(file_clean, "original clean\n");
  write_file(file_deleted, "original deleted\n");

  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;

  CrashRecovery cr;
  assert(cr.InitWithDbPath(test_db));

  // 1. Open files and make unsaved dirty edits
  {
    EditorController controller;
    controller.SetResources(res);
    controller.SetExtensionRegistry(registry);
    controller.crash_recovery = &cr;

    controller.OpenPath(lsp, hl, file_changed.string());
    controller.OpenPath(lsp, hl, file_clean.string());
    controller.OpenPath(lsp, hl, file_deleted.string());
    assert(controller.editors.size() == 3);

    // Make dirty edits
    controller.editors[0]->Insert("dirty edit in changed: ");
    controller.editors[1]->Insert("dirty edit in clean: ");
    controller.editors[2]->Insert("dirty edit in deleted: ");
    assert(controller.editors[0]->is_dirty);
    assert(controller.editors[1]->is_dirty);
    assert(controller.editors[2]->is_dirty);

    // Save dirty buffers to crash recovery snapshot
    cr.SaveDirtyBuffers(controller);

    auto unsaved1 = cr.LoadBuffer(file_changed.string());
    assert(unsaved1.has_value());
    assert(unsaved1->has_disk_record);
    assert(unsaved1->disk_stamp.has_value());
    assert(unsaved1->disk_hash != 0);

    // Simulate session kill / crash (clear editors without saving)
    controller.editors.clear();
  }

  // 2. Modify file_changed on disk externally (e.g. by agent or git)
  write_file(file_changed, "agent wrote new content\n");

  // 3. Delete file_deleted on disk
  fs::remove(file_deleted);

  // 4. file_clean is untouched on disk

  // 5. Reopen session via EditorController (restores from crash recovery)
  {
    EditorController controller;
    controller.SetResources(res);
    controller.SetExtensionRegistry(registry);
    controller.crash_recovery = &cr;

    // A) Restore file_changed: disk changed externally since crash!
    controller.OpenPath(lsp, hl, file_changed.string());
    assert(controller.editors.size() == 1);
    auto &ed_changed = controller.editors[0];
    assert(ed_changed->is_dirty);
    assert(ed_changed->buffer.GetRange(ed_changed->buffer.GetWholeRange()) == "dirty edit in changed: original changed\n");
    assert(ed_changed->disk_notice == Editor::DiskNotice::CHANGED);
    assert(ed_changed->SaveWouldOverwrite());

    // B) Restore file_clean: disk did NOT change since crash!
    controller.OpenPath(lsp, hl, file_clean.string());
    assert(controller.editors.size() == 2);
    auto &ed_clean = controller.editors[1];
    assert(ed_clean->is_dirty);
    assert(ed_clean->buffer.GetRange(ed_clean->buffer.GetWholeRange()) == "dirty edit in clean: original clean\n");
    assert(ed_clean->disk_notice == Editor::DiskNotice::NONE);
    assert(!ed_clean->SaveWouldOverwrite());

    // C) Restore file_deleted: file was deleted on disk since crash!
    controller.OpenPath(lsp, hl, file_deleted.string());
    assert(controller.editors.size() == 3);
    auto &ed_deleted = controller.editors[2];
    assert(ed_deleted->is_dirty);
    assert(ed_deleted->buffer.GetRange(ed_deleted->buffer.GetWholeRange()) == "dirty edit in deleted: original deleted\n");
    assert(ed_deleted->disk_notice == Editor::DiskNotice::DELETED);

    controller.editors.clear();
  }

  cr.Close();
  fs::remove_all(temp_dir);
}
REGISTER_TEST(test_crash_recovery_disk_change_detection);

// An external write that keeps size and mtime (same-size rewrite, mtime put
// back) leaves the stamp equal: the restore must still compare the bytes.
void test_crash_recovery_same_stamp_rewrite()
{
  namespace fs = std::filesystem;
  fs::path temp_dir = fs::temp_directory_path() / "redactor_crash_same_stamp_test";
  fs::remove_all(temp_dir);
  fs::create_directories(temp_dir);

  std::string test_db = (temp_dir / "crash_test.db").string();
  fs::path file = temp_dir / "same.txt";

  auto write_file = [](const fs::path &p, const std::string &txt) {
    std::ofstream(p, std::ios::binary | std::ios::trunc) << txt;
  };

  write_file(file, "original same\n");
  fs::file_time_type original_mtime = fs::last_write_time(file);

  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;

  CrashRecovery cr;
  assert(cr.InitWithDbPath(test_db));

  {
    EditorController controller;
    controller.SetResources(res);
    controller.SetExtensionRegistry(registry);
    controller.crash_recovery = &cr;

    controller.OpenPath(lsp, hl, file.string());
    controller.editors[0]->Insert("dirty edit: ");
    cr.SaveDirtyBuffers(controller);
    controller.editors.clear();
  }

  // Same size, different bytes, mtime restored: the stamp can't tell.
  write_file(file, "CHANGED  same\n"); // 14 bytes, like "original same\n"
  fs::last_write_time(file, original_mtime);

  {
    EditorController controller;
    controller.SetResources(res);
    controller.SetExtensionRegistry(registry);
    controller.crash_recovery = &cr;

    controller.OpenPath(lsp, hl, file.string());
    assert(controller.editors.size() == 1);
    auto &ed = controller.editors[0];
    assert(ed->is_dirty);
    assert(ed->buffer.GetRange(ed->buffer.GetWholeRange()) == "dirty edit: original same\n");
    assert(ed->disk_notice == Editor::DiskNotice::CHANGED);
    assert(ed->SaveWouldOverwrite());
    controller.editors.clear();
  }

  cr.Close();
  fs::remove_all(temp_dir);
}
REGISTER_TEST(test_crash_recovery_same_stamp_rewrite);
