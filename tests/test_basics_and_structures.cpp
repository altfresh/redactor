#include "test_common.hpp"
#include "Basics/Paths.hpp"
#include "Gfx/ResourcePack.hpp"
#include "TextEngine/TableView.hpp"
#include "TextEngine/Editor.hpp"
#include "Services/LspService.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "Basics/StrBuf.hpp"
#include "Basics/ScratchArena.hpp"
#include "Basics/StringSearch.hpp"
#include "Basics/EditorConfig.hpp"
#include "Basics/TempStringBuf.hpp"
#include "Redactor/Config.hpp"
#include "Redactor/Toasts.hpp"
#include "Ext/Notify.hpp"
#include "Ext/UmkaRunner.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Redactor/FileIcons.hpp"
#include "Redactor/FileTree.hpp"
#include "Basics/FileWatcher.hpp"
#include "LSP/JsonWriter.hpp"
#include "LSP/JsonReader.hpp"
#include "TextEngine/FoldDetector.hpp"
#include "Basics/CmdBuf.hpp"
#include "Redactor/ClaudeBridge.hpp"
#include "Redactor/LlmService.hpp"
#include "Terminal/VtWindow.hpp"
#include "Basics/FS.hpp"
#include "Basics/Utf8.hpp"
#include "Basics/Text.hpp"
#include "TextEngine/Buffer.hpp"
#include "cJSON.h"
#include "sqlite3.h"
#include "Redactor/EmbeddingEngine.hpp"
#include "Redactor/SqliteStmt.hpp"
#include "Basics/Clipboard.hpp"
#include "Basics/TomlValue.hpp"
#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

void test_strbuf()
{
  // Test basic creation and additions
  StrBuf buf = StrBuf::Create(16);
  assert(buf.capacity == 16);
  assert(buf.size == 0);

  std::string_view s1 = buf.AddStr("abc");
  assert(s1 == "abc");
  assert(buf.size == 4); // "abc" + null terminator
  assert(buf.data[3] == 0);
  assert(std::string_view((char*)buf.data, 3) == "abc");

  std::string_view s2 = buf.AddStr("defg");
  assert(s2 == "defg");
  assert(buf.size == 9); // "abc\0" + "defg\0"
  assert(buf.data[8] == 0);
  assert(std::string_view((char*)buf.data + 4, 4) == "defg");

  // Verify that subsequent strings are correctly null-terminated and do not overwrite each other's null terminators
  assert(buf.data[3] == 0); 
  assert(buf.data[8] == 0);

  // Test AddFormat
  std::string_view s3 = buf.AddFormat("x=%d", 42);
  assert(s3 == "x=42");
  assert(buf.size == 14); // 9 + 5 ("x=42\0")
  assert(buf.data[13] == 0);
  assert(buf.data[8] == 0); // Previous string's null terminator remains untouched!

  buf.Destroy();
}
REGISTER_TEST(test_strbuf);

void test_temp_string_buf()
{
  // Test normal size string
  TempStringBuf normal("hello");
  assert(std::string_view(normal.c_str()) == "hello");

  // Test limit size string (511 chars + null)
  std::string limit_str(511, 'a');
  TempStringBuf limit_buf(limit_str);
  assert(std::string_view(limit_buf.c_str()) == limit_str);

  // Longer than the inline buffer: kept whole on the heap, not cut off or thrown.
  std::string long_str(512, 'b');
  TempStringBuf long_buf(long_str);
  assert(long_buf.view() == long_str && std::string_view(long_buf.c_str()) == long_str);

  // An append that crosses the inline limit keeps what came before.
  TempStringBuf grown(limit_str);
  grown += "xyz";
  assert(grown.size() == 514 && grown.view() == limit_str + "xyz");
  grown += "!";
  assert(grown.view() == limit_str + "xyz!");
  grown.clear();
  assert(grown.empty() && grown.view().empty());
  grown += "short";
  assert(grown == "short" && std::string_view(grown.c_str()) == "short");

  // Fmt past the inline limit formats the whole text.
  auto long_fmt = TempStringBuf::Fmt("%s-%d", std::string(600, 'c').c_str(), 7);
  assert(long_fmt.size() == 602 && long_fmt.view() == std::string(600, 'c') + "-7");

  // A copy of a spilled one is a separate string.
  TempStringBuf copy = long_buf;
  long_buf.clear();
  assert(copy.view() == long_str);

  // Test size, empty, view, Fmt, append, operator+=
  TempStringBuf empty_buf;
  assert(empty_buf.empty());
  assert(empty_buf.size() == 0);

  auto formatted = TempStringBuf::Fmt("Value: %d, Str: %s", 42, "test");
  assert(!formatted.empty());
  assert(formatted.size() == 20);
  assert(formatted == "Value: 42, Str: test");
  assert(formatted.view() == "Value: 42, Str: test");

  formatted += " [appended]";
  assert(formatted == "Value: 42, Str: test [appended]");
  assert(formatted.size() == 31);

  formatted.clear();
  assert(formatted.empty());
  assert(formatted.size() == 0);
  assert(formatted == "");
}
REGISTER_TEST(test_temp_string_buf);

void test_parse_hex()
{
  // Valid hex codes
  auto c1 = Config::ParseHex("#FFFFFF");
  assert(c1.has_value());
  assert(*c1 == 0xFFFFFFFF);

  auto c2 = Config::ParseHex("#123456");
  assert(c2.has_value());
  assert(*c2 == 0x123456FF);

  // Invalid prefix
  auto c3 = Config::ParseHex("1234567");
  assert(!c3.has_value());

  // Invalid length
  auto c4 = Config::ParseHex("#12345");
  assert(!c4.has_value());

  auto c5 = Config::ParseHex("#1234567");
  assert(!c5.has_value());

  // Invalid characters
  auto c6 = Config::ParseHex("#12345G");
  assert(!c6.has_value());

  // Test safety against non-null-terminated string_view slicing
  char text[] = "#1234567"; // 8 chars + null
  std::string_view slice(text, 7); // "#123456"
  auto c7 = Config::ParseHex(slice);
  assert(c7.has_value());
  assert(*c7 == 0x123456FF); // parsed "#123456", ignored "7"

  // With alpha
  auto c8 = Config::ParseHex("#12345680");
  assert(c8.has_value());
  assert(*c8 == 0x12345680);
  assert(!Config::ParseHex("#1234568G").has_value());
}
REGISTER_TEST(test_parse_hex);

void test_file_icons()
{
  auto dir_open = GetFileIcon("my_dir", true, true);
  assert(dir_open.icon_id == "img.icons.open_dir");
  assert(dir_open.color == 0xE8B84BFF);

  auto dir_closed = GetFileIcon("my_dir", true, false);
  assert(dir_closed.icon_id == "img.icons.open_dir");
  assert(dir_closed.color == 0xD6A838FF);

  auto cpp_icon = GetFileIcon("main.cpp", false);
  assert(cpp_icon.icon_id == "img.icons.open_file");
  assert(cpp_icon.color == 0x5C9CD6FF);

  auto hpp_icon = GetFileIcon("header.hpp", false);
  assert(hpp_icon.color == 0x9B59B6FF);

  auto ts_icon = GetFileIcon("app.ts", false);
  assert(ts_icon.color == 0x3178C6FF);

  auto md_icon = GetFileIcon("README.md", false);
  assert(md_icon.color == 0x42A5F5FF);

  auto txt_icon = GetFileIcon("notes.txt", false);
  assert(txt_icon.color == 0xCCCCCCFF);

  auto db_icon = GetFileIcon("data.db", false);
  assert(db_icon.icon_id == "img.icons.sqlite");
  assert(db_icon.color == 0x4CAF50FF);

  auto sqlite_icon = GetFileIcon("mydb.sqlite3", false);
  assert(sqlite_icon.icon_id == "img.icons.sqlite");
  assert(sqlite_icon.color == 0x4CAF50FF);

  auto unknown_icon = GetFileIcon("binary.bin", false);
  assert(unknown_icon.color == 0xAAAAAAFF);
}
REGISTER_TEST(test_file_icons);

void test_treeview_drag_and_drop()
{
  std::filesystem::path temp_dir = std::filesystem::temp_directory_path() / "redactor_dnd_test";
  std::filesystem::remove_all(temp_dir);
  std::filesystem::create_directories(temp_dir / "folder_a");
  std::filesystem::create_directories(temp_dir / "folder_b");

  std::ofstream(temp_dir / "folder_a" / "item.txt") << "drag test";

  FileTree tree(temp_dir.string());
  assert(tree.GetRoot() != nullptr);

  // Move item.txt from folder_a into folder_b
  std::string src_file = (temp_dir / "folder_a" / "item.txt").string();
  std::string dst_dir = (temp_dir / "folder_b").string();

  FileTree::OpResult moved = FileTree::Move(src_file, dst_dir);
  assert(moved.error.empty());
  assert(moved.path == (temp_dir / "folder_b" / "item.txt").string());
  assert(std::filesystem::exists(temp_dir / "folder_b" / "item.txt"));
  assert(!std::filesystem::exists(temp_dir / "folder_a" / "item.txt"));

  // Out of a folder to the project root, and back in
  std::string root = temp_dir.string();
  assert(FileTree::Move((temp_dir / "folder_b" / "item.txt").string(), root).error.empty());
  assert(std::filesystem::exists(temp_dir / "item.txt"));
  assert(FileTree::Move((temp_dir / "item.txt").string(), (temp_dir / "folder_a").string()).error.empty());
  assert(std::filesystem::exists(temp_dir / "folder_a" / "item.txt"));

  // A folder moves with its contents
  std::filesystem::create_directories(temp_dir / "folder_a" / "sub");
  std::ofstream(temp_dir / "folder_a" / "sub" / "deep.txt") << "deep";
  assert(FileTree::Move((temp_dir / "folder_a" / "sub").string(), (temp_dir / "folder_b").string()).error.empty());
  assert(std::filesystem::exists(temp_dir / "folder_b" / "sub" / "deep.txt"));

  // Refused: already there, a folder into itself or its own subfolder,
  // replacing a file of the same name, a destination that isn't a folder
  std::string item = (temp_dir / "folder_a" / "item.txt").string();
  assert(!FileTree::CanMove(item, (temp_dir / "folder_a").string()));
  assert(!FileTree::CanMove(item, (temp_dir / "folder_a" / "").string()));
  assert(!FileTree::CanMove((temp_dir / "folder_b").string(), (temp_dir / "folder_b").string()));
  assert(!FileTree::CanMove((temp_dir / "folder_b").string(), (temp_dir / "folder_b" / "sub").string()));
  std::ofstream(temp_dir / "folder_b" / "item.txt") << "other";
  assert(!FileTree::Move(item, (temp_dir / "folder_b").string()).error.empty());
  assert(std::filesystem::exists(temp_dir / "folder_a" / "item.txt"));
  assert(FS::ReadRawFileString((temp_dir / "folder_b" / "item.txt").string()) == "other");
  assert(!FileTree::CanMove(item, (temp_dir / "folder_b" / "item.txt").string()));
  assert(!FileTree::CanMove((temp_dir / "missing.txt").string(), root));
  // A folder may still go up and out of a sibling's way
  assert(FileTree::CanMove((temp_dir / "folder_b" / "sub").string(), root));

  std::filesystem::remove_all(temp_dir);
}
REGISTER_TEST(test_treeview_drag_and_drop);

// Create, rename, copy and remove from the tree's context menu: each refuses
// to replace what's there, and leaves the disk alone when it fails.
void test_file_tree_file_ops()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor file ops";
  fs::remove_all(dir);
  fs::create_directories(dir / "sub" / "deep");
  std::ofstream(dir / "a.txt") << "keep me";
  std::ofstream(dir / "sub" / "deep" / "d.txt") << "deep";

  // Where new things go: a folder itself, or a file's folder.
  assert(FileTree::TargetDir((dir / "sub").string()) == (dir / "sub").string());
  assert(FileTree::TargetDir((dir / "sub" / "").string()) == (dir / "sub").string());
  assert(FileTree::TargetDir((dir / "a.txt").string()) == dir.string());

  // New file: made empty, but never over an existing one.
  FileTree::OpResult made = FileTree::NewFile(dir.string(), "b.txt");
  assert(made.error.empty() && made.path == (dir / "b.txt").string());
  assert(FS::ReadRawFileString(made.path) == "");
  assert(!FileTree::NewFile(dir.string(), "a.txt").error.empty());
  assert(FS::ReadRawFileString((dir / "a.txt").string()) == "keep me");
  for (const char *bad : {"", ".", "..", "sub/x.txt"}) {
    assert(!FileTree::NewFile(dir.string(), bad).error.empty());
  }
  assert(!fs::exists(dir / "sub" / "x.txt"));

  // New folder: made, but never over an existing file or folder.
  FileTree::OpResult folder_made = FileTree::NewFolder(dir.string(), "new_dir");
  assert(folder_made.error.empty() && folder_made.path == (dir / "new_dir").string());
  assert(fs::is_directory(folder_made.path));
  assert(!FileTree::NewFolder(dir.string(), "new_dir").error.empty());
  assert(!FileTree::NewFolder(dir.string(), "a.txt").error.empty());
  for (const char *bad : {"", ".", "..", "sub/x"}) {
    assert(!FileTree::NewFolder(dir.string(), bad).error.empty());
  }
  assert(!fs::exists(dir / "sub" / "x"));

  // Rename: unchanged is fine, a taken name or a path isn't.
  FileTree::OpResult same = FileTree::Rename((dir / "b.txt").string(), "b.txt");
  assert(same.error.empty() && same.path == (dir / "b.txt").string());
  assert(!FileTree::Rename((dir / "b.txt").string(), "a.txt").error.empty());
  assert(FS::ReadRawFileString((dir / "a.txt").string()) == "keep me");
  assert(!FileTree::Rename((dir / "b.txt").string(), "../b.txt").error.empty());
  FileTree::OpResult renamed = FileTree::Rename((dir / "b.txt").string(), "c.txt");
  assert(renamed.error.empty() && renamed.path == (dir / "c.txt").string());
  assert(fs::exists(dir / "c.txt") && !fs::exists(dir / "b.txt"));

  // Copy: a folder with everything in it, but not into itself, and not over
  // something of the same name.
  FileTree::OpResult copied = FileTree::Copy((dir / "sub").string(), (dir / "c_dir").string());
  assert(!copied.error.empty());  // not a folder yet
  fs::create_directories(dir / "c_dir");
  copied = FileTree::Copy((dir / "sub").string(), (dir / "c_dir").string());
  assert(copied.error.empty() && copied.path == (dir / "c_dir" / "sub").string());
  assert(FS::ReadRawFileString((dir / "c_dir" / "sub" / "deep" / "d.txt").string()) == "deep");
  assert(!FileTree::Copy((dir / "sub").string(), (dir / "sub").string()).error.empty());
  assert(!FileTree::Copy((dir / "sub").string(), (dir / "sub" / "deep").string()).error.empty());
  assert(!fs::exists(dir / "sub" / "sub") && !fs::exists(dir / "sub" / "deep" / "sub"));
  assert(!FileTree::Copy((dir / "a.txt").string(), dir.string()).error.empty());
  assert(!FileTree::Copy((dir / "gone.txt").string(), (dir / "sub").string()).error.empty());

  // Remove: a folder and its contents.
  assert(FileTree::Remove((dir / "c_dir").string()).error.empty());
  assert(!fs::exists(dir / "c_dir"));

  fs::remove_all(dir);
}
REGISTER_TEST(test_file_tree_file_ops);

// Folders first, then by name ignoring case.
void test_file_tree_order()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor tree order";
  fs::remove_all(dir);
  fs::create_directories(dir / "zeta");
  fs::create_directories(dir / "Alpha");
  for (const char *name : {"b.txt", "A.txt", "c.txt", "a.txt"}) {
    std::ofstream(dir / name) << "";
  }

  FileTree tree(dir.string());
  std::vector<std::string> names;
  for (FileTree::Node *n = tree.GetChild(*tree.GetRoot()); n; n = tree.GetSibling(*n)) {
    names.push_back(n->path.filename().string());
  }
  assert((names == std::vector<std::string>{"Alpha", "zeta", "A.txt", "a.txt", "b.txt", "c.txt"}));

  fs::remove_all(dir);
}
REGISTER_TEST(test_file_tree_order);

void test_symlinks_in_fs_and_file_tree()
{
  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor_symlink_test";
  fs::remove_all(dir);
  fs::create_directories(dir / "target_dir");
  
  std::ofstream(dir / "target_file.txt") << "content from target file\n";
  std::ofstream(dir / "target_dir" / "nested.txt") << "nested content\n";

  std::error_code ec;
  // 1. Symlinked file
  fs::create_symlink(dir / "target_file.txt", dir / "sym_file.txt", ec);
  assert(!ec);

  // 2. Symlinked directory
  fs::create_directory_symlink(dir / "target_dir", dir / "sym_dir", ec);
  assert(!ec);

  // 3. Broken symlink
  fs::create_symlink(dir / "does_not_exist.txt", dir / "broken_link.txt", ec);
  assert(!ec);

  // 4. Recursive symlink cycle back to dir root
  fs::create_directory_symlink(dir, dir / "cycle_to_root", ec);
  assert(!ec);

  // Test FS::Local::ListDir
  std::vector<FS::Entry> entries = FS::Local::ListDir(dir.string());
  std::unordered_map<std::string, FS::Entry> entry_map;
  for (const auto &e : entries) {
    entry_map[fs::path(e.path).filename().string()] = e;
  }

  // target_file.txt: regular file
  assert(entry_map.contains("target_file.txt"));
  assert(!entry_map["target_file.txt"].is_dir);
  assert(!entry_map["target_file.txt"].is_symlink);

  // target_dir: regular directory
  assert(entry_map.contains("target_dir"));
  assert(entry_map["target_dir"].is_dir);
  assert(!entry_map["target_dir"].is_symlink);

  // sym_file.txt: symlinked file
  assert(entry_map.contains("sym_file.txt"));
  assert(!entry_map["sym_file.txt"].is_dir);
  assert(entry_map["sym_file.txt"].is_symlink);

  // sym_dir: symlinked directory
  assert(entry_map.contains("sym_dir"));
  assert(entry_map["sym_dir"].is_dir);
  assert(entry_map["sym_dir"].is_symlink);

  // broken_link.txt: broken symlink
  assert(entry_map.contains("broken_link.txt"));
  assert(!entry_map["broken_link.txt"].is_dir);
  assert(entry_map["broken_link.txt"].is_symlink);

  // cycle_to_root: directory symlink cycle
  assert(entry_map.contains("cycle_to_root"));
  assert(entry_map["cycle_to_root"].is_dir);
  assert(entry_map["cycle_to_root"].is_symlink);

  // Test FileTree
  FileTree tree(dir.string());
  assert(tree.GetRoot() != nullptr);

  // Verify FileTree does NOT get stuck in infinite recursion on cycle_to_root
  FileTree::Node *sym_file_node = nullptr;
  FileTree::Node *sym_dir_node = nullptr;
  FileTree::Node *cycle_node = nullptr;
  FileTree::ID sym_dir_id = 0;
  FileTree::ID cycle_id = 0;

  for (size_t i = 0; i < tree.nodes.size(); ++i) {
    auto &n = tree.nodes[i];
    std::string fname = n.path.filename().string();
    if (fname == "sym_file.txt") {
      sym_file_node = &n;
    } else if (fname == "sym_dir") {
      sym_dir_node = &n;
      sym_dir_id = (FileTree::ID)(i + 1);
    } else if (fname == "cycle_to_root") {
      cycle_node = &n;
      cycle_id = (FileTree::ID)(i + 1);
    }
  }

  // Symlinked file is in tree, not a directory, marked is_symlink
  assert(sym_file_node != nullptr);
  assert(!sym_file_node->is_directory);
  assert(sym_file_node->is_symlink);

  // Reading the symlinked file through FS returns the target's content
  auto file_str = FS::ReadRawFileString(sym_file_node->path.string());
  assert(file_str.has_value());
  assert(*file_str == "content from target file\n");

  // Symlinked directory is in tree, is a directory, marked is_symlink, children not yet populated
  assert(sym_dir_node != nullptr);
  assert(sym_dir_node->is_directory);
  assert(sym_dir_node->is_symlink);
  assert(!sym_dir_node->children_populated);
  assert(sym_dir_node->first_child == 0);

  // Populate children of sym_dir on demand
  assert(sym_dir_id != 0);
  tree.PopulateChildren(sym_dir_id);
  sym_dir_node = tree.GetNode(sym_dir_id);
  assert(sym_dir_node->children_populated);
  assert(sym_dir_node->first_child != 0);

  // Check that nested.txt is now a child of sym_dir
  FileTree::Node *child = tree.GetChild(*sym_dir_node);
  assert(child != nullptr);
  assert(child->path.filename().string() == "nested.txt");
  assert(!child->is_directory);

  // Test cycle avoidance: cycle_to_root points to dir (its ancestor).
  // Populating sym_dir above may have reallocated tree.nodes, so look the
  // node up again rather than reuse the pointer from the scan.
  assert(cycle_node != nullptr);
  assert(cycle_id != 0);
  cycle_node = tree.GetNode(cycle_id);
  assert(!cycle_node->children_populated);
  tree.PopulateChildren(cycle_id);
  cycle_node = tree.GetNode(cycle_id);
  // Cycle was detected: children not added
  assert(cycle_node->first_child == 0);

  // Test Refresh preserves open populated state
  sym_dir_node = tree.GetNode(sym_dir_id);
  sym_dir_node->is_open = true;
  tree.Refresh();
  sym_dir_node = nullptr;
  for (auto &n : tree.nodes) {
    if (n.path.filename().string() == "sym_dir") {
      sym_dir_node = &n;
      break;
    }
  }
  assert(sym_dir_node != nullptr);
  assert(sym_dir_node->is_open);
  assert(sym_dir_node->children_populated);
  assert(sym_dir_node->first_child != 0);

  fs::remove_all(dir);
}
REGISTER_TEST(test_symlinks_in_fs_and_file_tree);

// Names coming and going in watched folders are reported, at most once per
// MIN_INTERVAL_MS; contents changing and unwatched subfolders aren't.
void test_file_watcher()
{
  FileWatcher watcher;
  if (!watcher.Available()) TestSkip("no file watcher on this platform");

#if !(defined(__linux__) && !defined(__EMSCRIPTEN__))
  auto poll_event = [&](U64 t, int timeout_ms = 500) -> bool {
    auto start = std::chrono::steady_clock::now();
    for (;;) {
      if (watcher.Poll(t)) return true;
      if (std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count() >= timeout_ms) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  };
#endif

  auto check_no_event = [&](U64 t) {
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    assert(!watcher.Poll(t));
#else
    assert(!poll_event(t, 40));
#endif
  };

  auto wait_event = [&](U64 t) -> bool {
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    return watcher.Poll(t);
#else
    return poll_event(t, 1000);
#endif
  };

  namespace fs = std::filesystem;
  fs::path dir = fs::temp_directory_path() / "redactor file watcher";
  fs::remove_all(dir);
  fs::create_directories(dir / "sub" / "unwatched");
  std::ofstream(dir / "a.txt") << "a";
  watcher.SetDirs({dir.string(), (dir / "sub").string()});

  U64 now = 1000;
  assert(!watcher.Poll(now));

  std::ofstream(dir / "b.txt") << "b";
  assert(wait_event(now));
  assert(!watcher.Poll(now));

  // Another change right away waits out the interval.
  fs::rename(dir / "b.txt", dir / "sub" / "b.txt");
  assert(!watcher.Poll(now + 10));
  assert(wait_event(now + FileWatcher::MIN_INTERVAL_MS));
  now += FileWatcher::MIN_INTERVAL_MS * 2;

  // Writing to a file that's there isn't a change to the tree.
  std::ofstream(dir / "a.txt", std::ios::app) << "more";
  check_no_event(now);

  // SQLite's per-transaction files come and go without a change.
  std::ofstream(dir / "x.db-journal") << "j";
  fs::remove(dir / "x.db-journal");
  check_no_event(now);

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  // Only the folders given are watched on inotify.
  std::ofstream(dir / "sub" / "unwatched" / "x.txt") << "x";
  assert(!watcher.Poll(now));

  // Removing a folder from the set stops it being watched.
  watcher.SetDirs({dir.string()});
  fs::remove(dir / "sub" / "b.txt");
  assert(!watcher.Poll(now));
  fs::remove(dir / "a.txt");
  assert(watcher.Poll(now));
#else
  // Recursive backends watch from the root, but skip changes inside excluded folders.
  fs::create_directories(dir / ".git");
  fs::create_directories(dir / "build");
  fs::create_directories(dir / "node_modules");
  std::ofstream(dir / ".git" / "HEAD") << "ref";
  check_no_event(now);
  std::ofstream(dir / "build" / "temp.o") << "o";
  check_no_event(now);
  std::ofstream(dir / "node_modules" / "pkg.json") << "{}";
  check_no_event(now);
  fs::remove(dir / "a.txt");
  assert(wait_event(now));
#endif

  fs::remove_all(dir);
}
REGISTER_TEST(test_file_watcher);

void test_file_watcher_filters()
{
  // Transient SQLite files
  assert(FileWatcher::IsTransient("history.db-journal"));
  assert(FileWatcher::IsTransient("data.db-wal"));
  assert(FileWatcher::IsTransient("cache.db-shm"));
  assert(!FileWatcher::IsTransient("history.db"));
  assert(!FileWatcher::IsTransient("my-wal-file.txt"));
  assert(!FileWatcher::IsTransient("journal.md"));

  // Excluded folders
  assert(FileWatcher::IsPathExcluded(".git"));
  assert(FileWatcher::IsPathExcluded(".git/HEAD"));
  assert(FileWatcher::IsPathExcluded(".git/objects/1a/2b"));
  assert(FileWatcher::IsPathExcluded("node_modules"));
  assert(FileWatcher::IsPathExcluded("node_modules/lodash/index.js"));
  assert(FileWatcher::IsPathExcluded("target"));
  assert(FileWatcher::IsPathExcluded("target/debug/app"));
  assert(FileWatcher::IsPathExcluded("build"));
  assert(FileWatcher::IsPathExcluded("build/unit_tests"));
  assert(FileWatcher::IsPathExcluded("vendor"));
  assert(FileWatcher::IsPathExcluded("vendor/bundle"));
  assert(FileWatcher::IsPathExcluded("vendored"));
  assert(FileWatcher::IsPathExcluded("vendored/lua/lua.h"));
  assert(FileWatcher::IsPathExcluded(".cache"));
  assert(FileWatcher::IsPathExcluded(".cache/thumbnails"));

  // Non-excluded folders and files with substrings
  assert(!FileWatcher::IsPathExcluded("src/main.cpp"));
  assert(!FileWatcher::IsPathExcluded("src/builder.cpp"));
  assert(!FileWatcher::IsPathExcluded("src/target_code.cpp"));
  assert(!FileWatcher::IsPathExcluded("src/vendor_utils.cpp"));
  assert(!FileWatcher::IsPathExcluded("src/git_status.cpp"));
  assert(!FileWatcher::IsPathExcluded("docs/build_instructions.md"));

  // Relative path excluded check
  assert(FileWatcher::IsRelativePathExcluded("/workspace/project/.git/HEAD", "/workspace/project"));
  assert(FileWatcher::IsRelativePathExcluded("/workspace/project/build/app", "/workspace/project"));
  assert(!FileWatcher::IsRelativePathExcluded("/workspace/project/src/app.cpp", "/workspace/project"));
  // When project root itself contains an excluded folder name, relative check doesn't falsely exclude files
  assert(!FileWatcher::IsRelativePathExcluded("/workspace/build/src/app.cpp", "/workspace/build"));
  assert(FileWatcher::IsRelativePathExcluded("/workspace/build/build/app.o", "/workspace/build"));
}
REGISTER_TEST(test_file_watcher_filters);

void test_json_writer_and_reader()
{
  // 1. Write structured JSON
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("title").String("Redactor IDE");
    writer.Key("version").Number(1.2);
    writer.Key("active").Bool(true);
    writer.Key("empty").Null();
    writer.Key("tags").BeginArray();
      writer.String("editor");
      writer.String("cpp");
    writer.EndArray();
    writer.Key("nested").BeginObject();
      writer.Key("inner").Number(42);
    writer.EndObject();
  writer.EndObject();

  std::string json_str = writer.ToString();
  assert(!json_str.empty());

  // 2. Read with JsonReader
  cJSON *parsed = cJSON_Parse(json_str.c_str());
  assert(parsed != nullptr);

  std::vector<std::string> errors;
  JsonReader reader(parsed, errors);

  std::string title;
  reader.Key("title").GetString(title);
  assert(title == "Redactor IDE");

  double ver = 0;
  reader.Key("version").GetNumber(ver);
  assert(ver == 1.2);

  bool act = false;
  reader.Key("active").GetBool(act);
  assert(act == true);

  std::vector<std::string> tags;
  reader.Key("tags").GetArray([&](JsonReader item) {
    std::string tag;
    item.GetString(tag);
    tags.push_back(tag);
    return false;
  });
  assert(tags.size() == 2);
  assert(tags[0] == "editor");
  assert(tags[1] == "cpp");

  double inner_val = 0;
  reader.Key("nested").Key("inner").GetNumber(inner_val);
  assert(inner_val == 42);

  // 3. Error reporting for missing key
  reader.Key("nonexistent").GetString(title);
  assert(errors.size() > 0);

  cJSON_Delete(parsed);
}
REGISTER_TEST(test_json_writer_and_reader);

void test_json_writer_another_writer_takes_tree()
{
  JsonWriter params;
  params.BeginObject();
    params.Key("text").String("whole file");
    params.Key("list").BeginArray();
      params.Number(1);
    params.EndArray();
  params.EndObject();

  JsonWriter packet;
  packet.BeginObject();
    packet.Key("method").String("m");
    packet.Key("params").AnotherWriter(std::move(params));
    packet.Key("after").Bool(true); // still goes into the outer object
  packet.EndObject();

  assert(params.root == nullptr && params.IsEmpty());
  assert(packet.ToString() == R"({"method":"m","params":{"text":"whole file","list":[1]},"after":true})");
}
REGISTER_TEST(test_json_writer_another_writer_takes_tree);

// A key longer than TempStringBuf's inline buffer (a deep file URI keying a
// WorkspaceEdit's changes) is written whole; it used to throw.
void test_json_writer_long_key()
{
  std::string uri = "file:///" + std::string(700, 'd') + "/main.cpp";
  JsonWriter writer;
  writer.BeginObject();
    writer.Key(uri).BeginArray();
    writer.EndArray();
    writer.Key("after").Bool(true);
  writer.EndObject();
  assert(writer.ToString() == "{\"" + uri + "\":[],\"after\":true}");
}
REGISTER_TEST(test_json_writer_long_key);

void test_structures_and_fold_detection()
{
  // 2. Test Fold Detection (C++ braces)
  Buffer cpp_buf;
  cpp_buf.Insert({0, 0}, "void testFunction() {\n    int a = 1;\n    int b = 2;\n    return a + b;\n}\n\nvoid second() {\n    int c = 3;\n}\n");
  auto cpp_folds = DetectFoldRanges(cpp_buf);
  assert(cpp_folds.size() >= 2);
  assert(cpp_folds[0].start_line == 0);
  assert(cpp_folds[0].end_line == 4);
  assert(cpp_folds[0].Contains(2));

  // 3. Test Fold Detection (Markdown headings)
  Buffer md_buf;
  md_buf.Insert({0, 0}, "# Header 1\nLine 1\nLine 2\n\n## Header 2\nLine 3\nLine 4\n");
  auto md_folds = DetectFoldRanges(md_buf);
  assert(!md_folds.empty());

  // 4. Test Indentation-based Fold Detection (#331)
  Buffer py_buf;
  py_buf.Insert({0, 0},
    "def outer():\n"
    "    if True:\n"
    "        x = 1\n"
    "        y = 2\n"
    "\n"
    "    return x\n"
    "print('done')\n");
  auto py_folds = DetectFoldRanges(py_buf);
  bool found_outer = false, found_inner = false;
  for (const auto &fr : py_folds) {
    if (fr.start_line == 0 && fr.end_line == 5) found_outer = true;
    if (fr.start_line == 1 && fr.end_line == 3) found_inner = true;
  }
  assert(found_outer);
  assert(found_inner);

  // Performance test for #331: single-pass O(N) fold detection on large buffer
  Buffer large_buf;
  std::string large_content;
  for (int i = 0; i < 5000; i++) {
    large_content += "def func_" + std::to_string(i) + "():\n";
    large_content += "    x = 1\n";
    large_content += "    y = 2\n";
  }
  large_buf.Insert({0, 0}, large_content);
  auto t_start = std::chrono::high_resolution_clock::now();
  auto large_folds = DetectFoldRanges(large_buf);
  auto t_end = std::chrono::high_resolution_clock::now();
  double elapsed_ms = std::chrono::duration<double, std::milli>(t_end - t_start).count();
  printf("  fold detection, 15000 lines: %.1f ms\n", elapsed_ms);
  assert(large_folds.size() >= 5000);
  // O(N): a few milliseconds when optimized. Unoptimized with sanitizers it is
  // ~40x slower and over the limit under parallel load, so timed only there.
#if defined(__OPTIMIZE__) && !defined(__SANITIZE_ADDRESS__)
  assert(elapsed_ms < 200.0);
#endif
}
REGISTER_TEST(test_structures_and_fold_detection);

void test_critical_fixes()
{
  // 1. Buffer move assignment frees old memory (no leak / no crash)
  {
    Buffer b1;
    b1.Insert({0, 0}, "Hello World\nLine 2\nLine 3");
    assert(b1.lines.size() == 3);

    Buffer b2;
    b2.Insert({0, 0}, "Replaced content");
    assert(b2.lines.size() == 1);

    // Move-assign b2 into b1. Old b1 lines must be freed, not leaked.
    b1 = std::move(b2);
    assert(b1.lines.size() == 1);
    assert(b1.GetRange(b1.GetWholeRange()) == "Replaced content");
    assert(b2.lines.empty());
    assert(b2.lines.size() == 0);
  }

  // 2. UTF-8 malformed continuation bytes produce replacement character
  {
    // Valid 2-byte sequence: é (U+00E9) = 0xC3 0xA9
    const char valid2[] = {(char)0xC3, (char)0xA9, 0};
    std::string_view sv2(valid2, 2);
    Rune r2 = Utf8::Next(sv2);
    assert(r2 == 0xE9); // é

    // Invalid 2-byte: leading byte says 2 bytes but second byte is not continuation
    const char invalid2[] = {(char)0xC3, (char)0x20, 0};
    std::string_view sv2i(invalid2, 2);
    Rune r2i = Utf8::Next(sv2i);
    assert(r2i == 0xFFFD); // replacement character

    // Invalid 3-byte: first continuation byte is wrong
    const char invalid3[] = {(char)0xE4, (char)0x20, (char)0x80, 0};
    std::string_view sv3i(invalid3, 3);
    Rune r3i = Utf8::Next(sv3i);
    assert(r3i == 0xFFFD);

    // Invalid 4-byte: third continuation byte is wrong
    const char invalid4[] = {(char)0xF0, (char)0x9F, (char)0x20, (char)0x80, 0};
    std::string_view sv4i(invalid4, 4);
    Rune r4i = Utf8::Next(sv4i);
    assert(r4i == 0xFFFD);

    // A stray continuation byte (0x80-0xBF) is a glyph of its own, read as
    // U+FFFD; returning 0 without moving hung callers that loop until empty (#235).
    const char invalid_lead[] = {(char)0x80, 0};
    std::string_view sv_lead(invalid_lead, 1);
    Rune r_lead = Utf8::Next(sv_lead);
    assert(r_lead == 0xFFFD && sv_lead.empty());
  }

  // 3. CmdBuf bounds validation: oversized size field triggers exception
  {
    CmdBuf buf;
    buf.PutCmd("hello");
    buf.PutStr("world");
    buf.PutInt(42);

    CmdBufRead reader(buf);

    // Normal reads should work fine
    auto cmd = reader.GetCmd();
    assert(cmd == "hello");
    auto str = reader.GetStr();
    assert(str == "world");
    auto val = reader.GetInt();
    assert(val == 42);
    assert(!reader.HasCmd());

    // Now craft a buffer with an oversized size field
    CmdBuf bad_buf;
    bad_buf.data.resize(sizeof(I64) * 2);
    I64 type_cmd = 1; // ITEM_CMD
    I64 huge_size = 999999;
    memcpy(bad_buf.data.data(), &type_cmd, sizeof(I64));
    memcpy(bad_buf.data.data() + sizeof(I64), &huge_size, sizeof(I64));

    CmdBufRead bad_reader(bad_buf);
    bool caught = false;
    try {
      bad_reader.GetCmd();
    } catch (const std::runtime_error &e) {
      caught = true;
      assert(std::string(e.what()).find("out of bounds") != std::string::npos);
    }
    assert(caught);
  }

  // 4. LlmService double-stop does not crash
  {
    MainInbox inbox;
    LlmService service(inbox);
    LlmConfig cfg;
    cfg.enabled = true;
    cfg.provider = "ollama";
    cfg.endpoint = "http://localhost:99999/api/generate"; // non-connectable
    cfg.model = "test";
    cfg.max_tokens = 16;
    cfg.temperature = 0.0f;

    service.Init(cfg);
    service.Stop();
    service.Stop(); // second stop must not crash or deadlock
  }

  // 5. ClaudeBridge JSON escaping: paths with special chars produce valid JSON
  {
    ClaudeBridge bridge;
    bridge.workspace_dir = "/tmp/test";

    // Path with quotes and backslashes
    std::string tricky_path = "C:\\Users\\test\\file \"name\".txt";
    std::string result = bridge.ToolOpenFile(tricky_path, 0, 0);

    cJSON *parsed = cJSON_Parse(result.c_str());
    assert(parsed != nullptr); // Must be valid JSON
    cJSON *path_item = cJSON_GetObjectItem(parsed, "path");
    assert(path_item != nullptr && cJSON_IsString(path_item));
    assert(std::string(path_item->valuestring) == tricky_path); // roundtrip
    cJSON_Delete(parsed);

    // Path with unicode
    std::string unicode_path = "/home/用户/документы/file.txt";
    result = bridge.ToolSaveDocument(unicode_path);
    parsed = cJSON_Parse(result.c_str());
    assert(parsed != nullptr);
    path_item = cJSON_GetObjectItem(parsed, "path");
    assert(path_item != nullptr && cJSON_IsString(path_item));
    assert(std::string(path_item->valuestring) == unicode_path);
    cJSON_Delete(parsed);
  }

  // 6. FS: reading nonexistent file returns nullopt (ftell safety)
  {
    auto result = FS::ReadRawFile("/nonexistent_path_12345/file.bin");
    assert(!result.has_value());

    auto result_str = FS::ReadRawFileString("/nonexistent_path_12345/file.txt");
    assert(!result_str.has_value());
  }

  // 7. Buffer: empty buffer SanitizeCursor returns {0,0}
  {
    Buffer empty_buf;
    BufferCurs sanitized = empty_buf.SanitizeCursor({5, 10});
    assert(sanitized.line == 0);
    assert(sanitized.column == 0);
  }

  // 8. Buffer: GetEndCursor on empty buffer returns {0,0} instead of crashing
  {
    Buffer empty_buf;
    BufferCurs end = empty_buf.GetEndCursor();
    assert(end.line == 0);
    assert(end.column == 0);

    // Non-empty buffer still works normally
    Buffer buf;
    buf.Insert({0, 0}, "Hello\nWorld");
    BufferCurs end2 = buf.GetEndCursor();
    assert(end2.line == 1);
    assert(end2.column == 5); // "World" is 5 bytes
  }

  // 9. VtWindow: out-of-bounds cursor doesn't crash
  {
    VtWindow vt(10, 5);
    // Write text normally
    std::string s = "AB";
    vt.Write({(U8*)s.data(), s.size()});
    assert(vt.screen[0].rune == 'A');
    assert(vt.screen[1].rune == 'B');

    // Move cursor way out of bounds via CSI, should be clamped
    std::string move_oob = "\x1b[999;999H";
    vt.Write({(U8*)move_oob.data(), move_oob.size()});
    assert(vt.cursor.x <= 9);
    assert(vt.cursor.y <= 4);
  }

  // 10. VtWindow: CSI parameters are capped to prevent overflow
  {
    VtWindow vt(10, 5);
    // Send absurdly large cursor position CSI sequence
    std::string huge_param = "\x1b[99999999;99999999H";
    vt.Write({(U8*)huge_param.data(), huge_param.size()});
    // Should be capped and clamped, not overflow
    assert(vt.cursor.x >= 0 && vt.cursor.x < vt.screen_size.x);
    assert(vt.cursor.y >= 0 && vt.cursor.y < vt.screen_size.y);
  }
}
REGISTER_TEST(test_critical_fixes);

#include "Services/CommandRegistry.hpp"
#include "Basics/AsyncJobPool.hpp"
#include <atomic>
#include <thread>
#include <chrono>

void test_command_registry()
{
  CommandRegistry reg;

  bool executed_save = false;
  bool executed_format = false;

  reg.Register({
    .id = "workbench.action.saveFile",
    .title = "Save File",
    .category = "File",
    .default_shortcut = "Ctrl+S",
    .execute = [&](CommandContext &/*ctx*/) {
      executed_save = true;
      return true;
    }
  });

  reg.Register({
    .id = "editor.action.format",
    .title = "Format Document",
    .category = "LSP",
    .default_shortcut = "Ctrl+Shift+I",
    .execute = [&](CommandContext &/*ctx*/) {
      executed_format = true;
      return true;
    },
    .is_enabled = [](const CommandContext &/*ctx*/) {
      return true;
    }
  });

  // Verify Get by ID
  const Command *cmd_save = reg.Get("workbench.action.saveFile");
  assert(cmd_save != nullptr);
  assert(cmd_save->title == "Save File");
  assert(cmd_save->category == "File");
  assert(cmd_save->GetDisplayLabel() == "File: Save File (Ctrl+S)");

  // Verify non-existent ID
  assert(reg.Get("unknown.id") == nullptr);

  // Verify Execute
  CommandContext dummy_ctx{};
  bool res_save = reg.Execute("workbench.action.saveFile", dummy_ctx);
  assert(res_save);
  assert(executed_save);

  bool res_format = reg.Execute("editor.action.format", dummy_ctx);
  assert(res_format);
  assert(executed_format);

  // Verify FindMatching (fuzzy search)
  auto matches = reg.FindMatching("save", dummy_ctx);
  assert(matches.size() == 1);
  assert(matches[0]->id == "workbench.action.saveFile");

  auto matches_fmt = reg.FindMatching("format", dummy_ctx);
  assert(matches_fmt.size() == 1);
  assert(matches_fmt[0]->id == "editor.action.format");

  // Closer matches first, whatever the order they were registered in: the
  // letters of "sort sel" are in order in both (the first's "l" from its
  // shortcut), its words only in the second.
  CommandRegistry ranked;
  ranked.Register({.id = "git.sidebar", .title = "Open Source Control Sidebar", .category = "Git",
                   .default_shortcut = "Ctrl+Shift+G"});
  ranked.Register({.id = "sortLines.sortSelection", .title = "Sort Selection", .category = "Sort Lines"});
  auto sorted = ranked.FindMatching("sort sel", dummy_ctx);
  assert(sorted.size() == 2 && sorted[0]->id == "sortLines.sortSelection");

  // Test SQLite commands
  bool executed_sqlite_open = false;
  bool executed_sqlite_new = false;
  bool executed_sqlite_exec = false;

  reg.Register({
    .id = "workbench.action.openSqlite",
    .title = "SQLite: Open Database Explorer",
    .category = "Database",
    .default_shortcut = "",
    .execute = [&](CommandContext &/*ctx*/) {
      executed_sqlite_open = true;
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.newQuery",
    .title = "SQLite: New SQL Query Editor",
    .category = "Database",
    .default_shortcut = "",
    .execute = [&](CommandContext &/*ctx*/) {
      executed_sqlite_new = true;
      return true;
    }
  });

  reg.Register({
    .id = "workbench.action.sqlite.executeQuery",
    .title = "SQLite: Execute SQL Query",
    .category = "Database",
    .default_shortcut = "Ctrl+Enter",
    .execute = [&](CommandContext &/*ctx*/) {
      executed_sqlite_exec = true;
      return true;
    }
  });

  assert(reg.Execute("workbench.action.openSqlite", dummy_ctx));
  assert(executed_sqlite_open);

  assert(reg.Execute("workbench.action.sqlite.newQuery", dummy_ctx));
  assert(executed_sqlite_new);

  assert(reg.Execute("workbench.action.sqlite.executeQuery", dummy_ctx));
  assert(executed_sqlite_exec);

  const Command *cmd_exec = reg.Get("workbench.action.sqlite.executeQuery");
  assert(cmd_exec != nullptr);
  assert(cmd_exec->default_shortcut == "Ctrl+Enter");
  assert(cmd_exec->category == "Database");

  auto matches_sqlite = reg.FindMatching("sqlite", dummy_ctx);
  assert(matches_sqlite.size() == 3);
}
REGISTER_TEST(test_command_registry);

void test_sqlite_query_scratchpad_logic()
{
  sqlite3 *db = nullptr;
  int rc = sqlite3_open(":memory:", &db);
  assert(rc == SQLITE_OK && db != nullptr);

  // 1. Create table (DDL)
  char *err = nullptr;
  rc = sqlite3_exec(db, "CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, email TEXT);", nullptr, nullptr, &err);
  assert(rc == SQLITE_OK);

  // Verify column count for DDL statement is 0
  sqlite3_stmt *stmt = nullptr;
  rc = sqlite3_prepare_v2(db, "INSERT INTO users (name, email) VALUES ('Alice', 'alice@redactor.io');", -1, &stmt, nullptr);
  assert(rc == SQLITE_OK);
  assert(sqlite3_column_count(stmt) == 0);
  rc = sqlite3_step(stmt);
  assert(rc == SQLITE_DONE);
  sqlite3_finalize(stmt);
  assert(sqlite3_changes(db) == 1);

  // 2. Query data (SELECT)
  rc = sqlite3_prepare_v2(db, "SELECT id, name, email FROM users;", -1, &stmt, nullptr);
  assert(rc == SQLITE_OK);
  assert(sqlite3_column_count(stmt) == 3);
  assert(std::string(sqlite3_column_name(stmt, 0)) == "id");
  assert(std::string(sqlite3_column_name(stmt, 1)) == "name");
  assert(std::string(sqlite3_column_name(stmt, 2)) == "email");

  int rows = 0;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    rows++;
    assert(std::string((const char*)sqlite3_column_text(stmt, 1)) == "Alice");
  }
  assert(rows == 1);
  sqlite3_finalize(stmt);

  // 3. Schema inspection via PRAGMA table_info
  rc = sqlite3_prepare_v2(db, "PRAGMA table_info(users);", -1, &stmt, nullptr);
  assert(rc == SQLITE_OK);
  int col_count = 0;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    col_count++;
  }
  assert(col_count == 3);
  sqlite3_finalize(stmt);

  // 4. Create a VIEW and verify view detection
  rc = sqlite3_exec(db, "CREATE VIEW active_users AS SELECT id, name FROM users;", nullptr, nullptr, &err);
  assert(rc == SQLITE_OK);

  rc = sqlite3_prepare_v2(db, "SELECT type, name FROM sqlite_master WHERE type IN ('table', 'view') ORDER BY type, name;", -1, &stmt, nullptr);
  assert(rc == SQLITE_OK);
  bool found_table = false;
  bool found_view = false;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    std::string type = (const char*)sqlite3_column_text(stmt, 0);
    std::string name = (const char*)sqlite3_column_text(stmt, 1);
    if (type == "table" && name == "users") found_table = true;
    if (type == "view" && name == "active_users") found_view = true;
  }
  assert(found_table);
  assert(found_view);
  sqlite3_finalize(stmt);

  // 5. Verify PRAGMA table_info detailed column flags: pk=1, notnull
  rc = sqlite3_prepare_v2(db, "PRAGMA table_info(users);", -1, &stmt, nullptr);
  assert(rc == SQLITE_OK);
  // Row 0: id (pk=1)
  assert(sqlite3_step(stmt) == SQLITE_ROW);
  assert(std::string((const char*)sqlite3_column_text(stmt, 1)) == "id");
  assert(sqlite3_column_int(stmt, 5) == 1); // pk
  // Row 1: name
  assert(sqlite3_step(stmt) == SQLITE_ROW);
  assert(std::string((const char*)sqlite3_column_text(stmt, 1)) == "name");
  assert(sqlite3_column_int(stmt, 5) == 0); // not pk
  sqlite3_finalize(stmt);

  // 6. Test quick action query formulations:
  // a) Select 100
  std::string q_select = "SELECT * FROM \"users\" LIMIT 100;";
  rc = sqlite3_prepare_v2(db, q_select.c_str(), -1, &stmt, nullptr);
  assert(rc == SQLITE_OK);
  assert(sqlite3_column_count(stmt) == 3);
  sqlite3_finalize(stmt);

  // b) Count
  std::string q_count = "SELECT COUNT(*) FROM \"users\";";
  rc = sqlite3_prepare_v2(db, q_count.c_str(), -1, &stmt, nullptr);
  assert(rc == SQLITE_OK);
  assert(sqlite3_step(stmt) == SQLITE_ROW);
  assert(sqlite3_column_int(stmt, 0) == 1);
  sqlite3_finalize(stmt);

  // 7. Multi-statement script execution with pzTail
  std::string script =
    "CREATE TABLE products (id INT, name TEXT, price REAL);\n"
    "INSERT INTO products VALUES (1, 'Widget', 19.99);\n"
    "INSERT INTO products VALUES (2, 'Gadget', 49.50);\n"
    "SELECT id, name, price FROM products ORDER BY id ASC;\n";

  const char *tail = script.c_str();
  int stmts_run = 0;
  int last_cols = 0;
  std::string last_csv;

  while (tail && *tail) {
    while (*tail && (std::isspace((unsigned char)*tail) || *tail == ';')) tail++;
    if (!*tail) break;

    const char *next_tail = nullptr;
    rc = sqlite3_prepare_v2(db, tail, -1, &stmt, &next_tail);
    assert(rc == SQLITE_OK);
    tail = next_tail;
    if (!stmt) continue;

    stmts_run++;
    int cols = sqlite3_column_count(stmt);
    if (cols == 0) {
      rc = sqlite3_step(stmt);
      assert(rc == SQLITE_DONE || rc == SQLITE_OK);
    } else {
      last_cols = cols;
      last_csv.clear();
      for (int i = 0; i < cols; i++) {
        last_csv += sqlite3_column_name(stmt, i);
        if (i < cols - 1) last_csv += ",";
      }
      last_csv += "\n";
      while (sqlite3_step(stmt) == SQLITE_ROW) {
        for (int i = 0; i < cols; i++) {
          const unsigned char *t = sqlite3_column_text(stmt, i);
          last_csv += t ? (const char*)t : "";
          if (i < cols - 1) last_csv += ",";
        }
        last_csv += "\n";
      }
    }
    sqlite3_finalize(stmt);
  }

  assert(stmts_run == 4);
  assert(last_cols == 3);
  assert(last_csv.find("Widget") != std::string::npos);
  assert(last_csv.find("Gadget") != std::string::npos);

  // 8. JSON generation verification
  std::string test_json = "[\n  {\"id\": \"1\", \"name\": \"Widget\", \"price\": \"19.99\"}\n]\n";
  cJSON *parsed_json = cJSON_Parse(test_json.c_str());
  assert(parsed_json != nullptr);
  assert(cJSON_GetArraySize(parsed_json) == 1);
  cJSON_Delete(parsed_json);

  // 9. Foreign Key introspection verification
  rc = sqlite3_exec(db, "CREATE TABLE authors (id INTEGER PRIMARY KEY, name TEXT);", nullptr, nullptr, nullptr);
  assert(rc == SQLITE_OK);
  rc = sqlite3_exec(db, "CREATE TABLE books (id INTEGER PRIMARY KEY, author_id INTEGER, title TEXT, FOREIGN KEY (author_id) REFERENCES authors(id));", nullptr, nullptr, nullptr);
  assert(rc == SQLITE_OK);

  sqlite3_stmt *fk_stmt = nullptr;
  rc = sqlite3_prepare_v2(db, "PRAGMA foreign_key_list(books);", -1, &fk_stmt, nullptr);
  assert(rc == SQLITE_OK);
  bool has_fk = false;
  while (sqlite3_step(fk_stmt) == SQLITE_ROW) {
    const unsigned char *to_tbl = sqlite3_column_text(fk_stmt, 2);
    const unsigned char *from_c = sqlite3_column_text(fk_stmt, 3);
    const unsigned char *to_c   = sqlite3_column_text(fk_stmt, 4);
    assert(std::string((const char*)to_tbl) == "authors");
    assert(std::string((const char*)from_c) == "author_id");
    assert(std::string((const char*)to_c) == "id");
    has_fk = true;
  }
  sqlite3_finalize(fk_stmt);
  assert(has_fk);

  // 10. Index introspection verification
  rc = sqlite3_exec(db, "CREATE UNIQUE INDEX idx_book_author_title ON books(author_id, title);", nullptr, nullptr, nullptr);
  assert(rc == SQLITE_OK);

  sqlite3_stmt *idx_stmt = nullptr;
  rc = sqlite3_prepare_v2(db, "PRAGMA index_list(books);", -1, &idx_stmt, nullptr);
  assert(rc == SQLITE_OK);
  bool has_idx = false;
  while (sqlite3_step(idx_stmt) == SQLITE_ROW) {
    const unsigned char *iname = sqlite3_column_text(idx_stmt, 1);
    int uniq = sqlite3_column_int(idx_stmt, 2);
    if (iname && std::string((const char*)iname) == "idx_book_author_title") {
      assert(uniq == 1);
      has_idx = true;
    }
  }
  sqlite3_finalize(idx_stmt);
  assert(has_idx);

  // Check columns in the index
  sqlite3_stmt *info_stmt = nullptr;
  rc = sqlite3_prepare_v2(db, "PRAGMA index_info(idx_book_author_title);", -1, &info_stmt, nullptr);
  assert(rc == SQLITE_OK);
  std::vector<std::string> idx_cols;
  while (sqlite3_step(info_stmt) == SQLITE_ROW) {
    const unsigned char *c = sqlite3_column_text(info_stmt, 2);
    if (c) idx_cols.push_back((const char*)c);
  }
  sqlite3_finalize(info_stmt);
  assert(idx_cols.size() == 2);
  assert(idx_cols[0] == "author_id");
  assert(idx_cols[1] == "title");

  sqlite3_close(db);
}
REGISTER_TEST(test_sqlite_query_scratchpad_logic);


void test_async_job_pool()
{
  MainInbox inbox;
  AsyncJobPool pool(inbox, 2);

  std::atomic<int> worker_counter{0};
  int main_thread_result = 0;
  int completions = 0;
  std::thread::id main_id = std::this_thread::get_id();

  pool.Enqueue([&worker_counter]() {
    worker_counter += 10;
  }, [&]() {
    assert(std::this_thread::get_id() == main_id);
    main_thread_result = worker_counter.load();
    completions++;
  });

  // The completion runs only when the inbox is drained, on this thread.
  for (int i = 0; i < 2000 && completions == 0; i++) {
    inbox.Drain();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  for (int i = 0; i < 5; i++) inbox.Drain();

  assert(worker_counter.load() == 10);
  assert(main_thread_result == 10);
  assert(completions == 1);
}
REGISTER_TEST(test_async_job_pool);

// Destroying the pool waits for the running task but drops the queued ones:
// their captures may already be gone with the pool's owner.
void test_async_job_pool_drops_queued_tasks()
{
#ifdef REDACTOR_NO_THREADS
  TestSkip("no worker threads");
#endif
  std::atomic<bool> started{false}, finished{false}, queued_ran{false};
  {
    MainInbox inbox;
    AsyncJobPool pool(inbox, 1);
    pool.Enqueue([&] {
      started = true;
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      finished = true;
    });
    pool.Enqueue([&] { queued_ran = true; });
    while (!started) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  assert(finished);
  assert(!queued_ran);
}
REGISTER_TEST(test_async_job_pool_drops_queued_tasks);

// Stop does what destroying the pool does, while the pool is still there:
// for an owner that frees what the tasks use before its members go. Later
// Enqueues do nothing, and a second Stop (the destructor's) is a no-op.
void test_async_job_pool_stop()
{
#ifdef REDACTOR_NO_THREADS
  TestSkip("no worker threads");
#endif
  std::atomic<bool> started{false}, finished{false}, queued_ran{false}, late_ran{false};
  MainInbox inbox;
  AsyncJobPool pool(inbox, 1);
  pool.Enqueue([&] {
    started = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    finished = true;
  });
  pool.Enqueue([&] { queued_ran = true; });
  while (!started) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  pool.Stop();
  assert(finished);
  assert(!queued_ran);
  pool.Enqueue([&] { late_ran = true; });
  pool.Stop();
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  assert(!late_ran);
  assert(pool.PendingTasks() == 0);
}
REGISTER_TEST(test_async_job_pool_stop);

#define REQUIRE(cond) do { if (!(cond)) { throw std::runtime_error(std::string("Assertion failed: ") + #cond + " at " + __FILE__ + ":" + std::to_string(__LINE__)); } } while(0)

void test_embedding_engine()
{
  EmbeddingEngine engine;
  bool ok = engine.Init();
  REQUIRE(ok);
  REQUIRE(!engine.IsMlActive());
  REQUIRE(engine.GetDimension() == 64);
  REQUIRE(engine.GetBackendName().find("hash") != std::string::npos);

  // Compute embedding for semantic queries
  auto emb_vec_calc = engine.Compute("calculate euclidean distance between two vectors");
  auto emb_vec_dist = engine.Compute("compute vector length and geometric distance");
  auto emb_fruit = engine.Compute("fresh banana apple orange strawberry smoothie recipe");

  REQUIRE(emb_vec_calc.size() == 64);
  REQUIRE(emb_vec_dist.size() == 64);
  REQUIRE(emb_fruit.size() == 64);

  // L2 unit normalization check
  double sum_sq = 0.0;
  for (float v : emb_vec_calc) sum_sq += v * v;
  REQUIRE(std::abs(sum_sq - 1.0) < 1e-3);

  // Cosine similarity comparison (unit vectors => dot product)
  auto dot = [](const std::vector<float> &a, const std::vector<float> &b) -> double {
    double d = 0.0;
    for (size_t i = 0; i < a.size(); i++) d += a[i] * b[i];
    return d;
  };

  double sim_related = dot(emb_vec_calc, emb_vec_dist);
  double sim_unrelated = dot(emb_vec_calc, emb_fruit);
  REQUIRE(sim_related > sim_unrelated);

  // Hash embedding direct test
  auto hash_emb = EmbeddingEngine::ComputeHashEmbedding("test hash projection", 64);
  REQUIRE(hash_emb.size() == 64);
  double hash_sum_sq = 0.0;
  for (float v : hash_emb) hash_sum_sq += v * v;
  REQUIRE(std::abs(hash_sum_sq - 1.0) < 1e-3);
}
REGISTER_TEST(test_embedding_engine);

void test_resource_root()
{
  namespace fs = std::filesystem;
  fs::path base = fs::temp_directory_path() / "redactor resource root test";
  fs::remove_all(base);

  auto make_root = [&](const fs::path &dir) {
    fs::create_directories(dir / "assets");
    std::ofstream(dir / "assets" / "icons2.png") << "x";
  };
  fs::path install = base / "install";
  fs::path build = base / "build";
  fs::path elsewhere = base / "elsewhere";
  make_root(install);
  make_root(build);
  fs::create_directories(build / "Release");
  fs::create_directories(elsewhere);

  // 1. The working directory wins, and stays relative ("" = no prefix), so
  //    running from the build directory behaves exactly as it always did.
  assert(Paths::FindResourceRoot(build.string(), install.string() + "/") == "");

  // 2. Launched from an unrelated directory: fall back to the executable's
  //    own directory, whether or not SDL's trailing separator is present.
  assert(Paths::FindResourceRoot(elsewhere.string(), install.string() + "/") == install.string());
  assert(Paths::FindResourceRoot(elsewhere.string(), install.string()) == install.string());

  // 3. build/Release/redactor: the executable's directory has no assets but
  //    its parent does.
  assert(Paths::FindResourceRoot(elsewhere.string(), (build / "Release").string() + "/") == build.string());

  // 4. Nothing matches -> "" (old behaviour), and an unrelated project that
  //    merely has an assets/ folder isn't mistaken for a resource root.
  fs::path project = base / "project";
  fs::create_directories(project / "assets");
  std::ofstream(project / "assets" / "logo.svg") << "x";
  assert(Paths::FindResourceRoot(project.string(), elsewhere.string() + "/") == "");
  assert(Paths::FindResourceRoot("", "").empty());

  // 5. Absolute paths pass through untouched
  std::string abs = (base / "some file.ttf").string();
  assert(Paths::Resource(abs) == abs);
  assert(Paths::Resource("").empty());

  // 6. In this process (launched from the build directory, or from anywhere
  //    else), the bundled assets are actually reachable.
  assert(fs::exists(Paths::Resource("assets/icons2.png")));
  assert(fs::exists(Paths::DefaultConfigFile()));

  // 7. The user's settings live in their own config folder, never next to
  //    the shipped defaults.
#if !defined(_WIN32) && !defined(__APPLE__) && !defined(__EMSCRIPTEN__)
  std::string old_xdg = getenv("XDG_CONFIG_HOME") ? getenv("XDG_CONFIG_HOME") : "";
  std::string old_home = getenv("HOME") ? getenv("HOME") : "";
  setenv("XDG_CONFIG_HOME", "/tmp/xdg", 1);
  assert(Paths::UserConfigFile() == "/tmp/xdg/redactor/redactor.toml");
  unsetenv("XDG_CONFIG_HOME");
  setenv("HOME", "/tmp/home", 1);
  assert(Paths::UserConfigFile() == "/tmp/home/.config/redactor/redactor.toml");
  unsetenv("HOME");
  assert(Paths::UserConfigFile().empty());
  if (!old_xdg.empty()) setenv("XDG_CONFIG_HOME", old_xdg.c_str(), 1);
  if (!old_home.empty()) setenv("HOME", old_home.c_str(), 1);
#endif

  fs::remove_all(base);
}
REGISTER_TEST(test_resource_root);

// The UI is measured at a fixed base font size and drawn at the display-scaled
// size. Those used to be one TTF_Font that Frame() resized back and forth every
// frame, which flushed SDL_ttf's glyph cache each time and made every glyph on
// screen get re-rasterized and re-uploaded twice per frame (16-22x slower in the
// web build). Each phase now has its own handle, and no handle is ever resized
// by switching phases.
void test_font_phases_use_separate_handles()
{
  assert(TTF_Init());

  ResLoader loader = ResLoader::Create();
  loader.AddFont("font.test", "assets/uifont.ttf", 20);
  loader.Load(nullptr);  // fonts only, so no renderer is needed
  ResourcePack &pack = loader.pack;

  // Starts in the RENDER phase at the size given to AddFont.
  TTF_Font *render_font = pack.GetFont("font.test");
  assert(render_font && TTF_GetFontSize(render_font) == 20.0f);

  pack.SetFontPhase(FontPhase::LAYOUT);
  TTF_Font *layout_font = pack.GetFont("font.test");
  assert(layout_font && layout_font != render_font);
  pack.SetFontPhase(FontPhase::RENDER);
  assert(pack.GetFont("font.test") == render_font);

  // Scaling the display resizes only the render handle.
  pack.SetRenderFontSize("font.test", 25.0f);
  assert(TTF_GetFontSize(render_font) == 25.0f);
  assert(TTF_GetFontSize(layout_font) == 20.0f);

  // Flipping phases every "frame" never changes either handle's size, which is
  // what used to invalidate the glyph cache.
  for (int frame = 0; frame < 5; frame++) {
    pack.SetFontPhase(FontPhase::LAYOUT);
    assert(pack.GetFont("font.test") == layout_font);
    assert(TTF_GetFontSize(pack.GetFont("font.test")) == 20.0f);
    pack.SetFontPhase(FontPhase::RENDER);
    pack.SetRenderFontSize("font.test", 25.0f);  // what RenderFrame does each frame
    assert(pack.GetFont("font.test") == render_font);
    assert(TTF_GetFontSize(pack.GetFont("font.test")) == 25.0f);
    assert(TTF_GetFontSize(layout_font) == 20.0f);
  }

  // Each phase reports its own metrics.
  int w_layout = 0, w_render = 0;
  TTF_MeasureString(layout_font, "Redactor", 0, 0, &w_layout, nullptr);
  TTF_MeasureString(render_font, "Redactor", 0, 0, &w_render, nullptr);
  assert(w_layout > 0 && w_render > w_layout);

  // Ligature settings apply to both handles.
  pack.SetLigatures(false);
  assert(TTF_GetFontDirection(layout_font) == TTF_DIRECTION_INVALID);
  assert(TTF_GetFontDirection(render_font) == TTF_DIRECTION_INVALID);
  pack.SetLigatures(true);
  assert(TTF_GetFontDirection(layout_font) == TTF_DIRECTION_LTR);
  assert(TTF_GetFontDirection(render_font) == TTF_DIRECTION_LTR);

  // An unknown id is still just null.
  assert(pack.GetFont("font.missing") == nullptr);

  loader.Destroy();
}
REGISTER_TEST(test_font_phases_use_separate_handles);

// Cells are drawn with the render font, but TableView::Open is often called while
// the UI is being built (font phase LAYOUT, base size 20). It used to measure with
// whatever the current phase gave it, so every column came out narrower than its text,
// by the UI scale (2.5x on a 2x display) with columns printing over each other.
void test_table_view_measures_with_the_render_font()
{
  assert(TTF_Init());
  ResLoader loader = ResLoader::Create();
  loader.AddFont("font.ui", "assets/uifont.ttf", 20);
  loader.Load(nullptr);
  ResourcePack &pack = loader.pack;
  pack.SetRenderFontSize("font.ui", 25.0f);

  const F32 padding = TableView::PAD;

  // The width a cell needs when drawn: measured with the render font, plus padding.
  auto needed = [&](const std::string &text) {
    int w = 0;
    pack.SetFontPhase(FontPhase::RENDER);
    TTF_MeasureString(pack.GetFont("font.ui"), text.data(), text.size(), 0, &w, nullptr);
    return (F32)w + padding * 2;
  };
  auto layout_measure = [&](const std::string &text) {
    int w = 0;
    pack.SetFontPhase(FontPhase::LAYOUT);
    TTF_MeasureString(pack.GetFont("font.ui"), text.data(), text.size(), 0, &w, nullptr);
    return (F32)w + padding * 2;
  };
  const std::string widest = "someone@example.com";
  assert(needed(widest) > layout_measure(widest) + 1.0f);   // the two really differ

  // Opened during the layout phase, as the SQL and Table View buttons do.
  pack.SetFontPhase(FontPhase::LAYOUT);
  LspService lsp(std::vector<LspLaunch>{});
  HighlightScopes hl;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, pack, registry);
  ed.buffer.Insert({0, 0}, "id,email\n1,someone@example.com\n2,x\n");
  ed.SetCanShowTable(true);
  ed.ToggleTableView(pack);
  assert(pack.font_phase == FontPhase::LAYOUT);              // the caller's phase is put back
  assert(ed.Table()->ColWidth(1) >= needed(widest) - 0.5f); // wide enough for the drawn text
  loader.Destroy();
}
REGISTER_TEST(test_table_view_measures_with_the_render_font);

void test_find_all_matches()
{
  // 1. Empty query: no matches, no hang.
  assert(FindAllMatches("hello world", "", true).empty());
  assert(FindAllMatches("hello world", "", false).empty());

  // 2. No occurrence at all.
  assert(FindAllMatches("hello world", "xyz", true).empty());

  // 3. Case-sensitive: exact matches only, correct offsets/lengths.
  {
    auto m = FindAllMatches("Cat cat CAT cat", "cat", true);
    assert(m.size() == 2);
    assert(m[0] == std::make_pair((size_t)4, (size_t)3));
    assert(m[1] == std::make_pair((size_t)12, (size_t)3));
  }

  // 4. Case-insensitive: matches regardless of case.
  {
    auto m = FindAllMatches("Cat cat CAT cat", "cat", false);
    assert(m.size() == 4);
    assert(m[0].first == 0);
    assert(m[1].first == 4);
    assert(m[2].first == 8);
    assert(m[3].first == 12);
  }

  // 5. Regression for the case-insensitive search freeze (RedactorWindow's
  // UpdateSearchMatches, default match_case=false): a single-character
  // query with many occurrences must find each one exactly once and
  // terminate — a naive implementation that never advances its search
  // cursor loops forever here, pushing unbounded matches until the process
  // runs out of memory (confirmed live: default search on any file,
  // any typed letter). A bounded run of this assertion is itself part of
  // the regression guard.
  {
    auto m = FindAllMatches("aaaaa", "a", false);
    assert(m.size() == 5);
    for (size_t i = 0; i < m.size(); i++) {
      assert(m[i] == std::make_pair(i, (size_t)1));
    }
  }

  // 6. Overlapping potential matches consume non-overlapping: "aaaa" with
  // query "aa" must yield matches at 0 and 2, not 0/1/2 (which would
  // overlap) and not just one.
  {
    auto m = FindAllMatches("aaaa", "aa", true);
    assert(m.size() == 2);
    assert(m[0] == std::make_pair((size_t)0, (size_t)2));
    assert(m[1] == std::make_pair((size_t)2, (size_t)2));
  }

  // 7. A match ending exactly at the end of the text (boundary condition).
  {
    auto m = FindAllMatches("prefix-tail", "tail", false);
    assert(m.size() == 1);
    assert(m[0] == std::make_pair((size_t)7, (size_t)4));
  }
}
REGISTER_TEST(test_find_all_matches);

using Hits = std::vector<std::pair<size_t, size_t>>;

// Whole word: a match counts only between non-word characters (#460).
void test_search_matcher_whole_word()
{
  SearchOptions opts;
  opts.whole_word = true;
  SearchMatcher m("foo", opts);
  assert(m.Ok());
  assert(m.FindAll("foo foobar barfoo foo_ x.foo") == (Hits{{0, 3}, {25, 3}}));
  // Case-insensitive unless asked otherwise.
  assert(m.FindAll("Foo FOO") == (Hits{{0, 3}, {4, 3}}));
  opts.match_case = true;
  assert(SearchMatcher("foo", opts).FindAll("Foo foo") == (Hits{{4, 3}}));
  // At both ends of the text and on their own.
  assert(SearchMatcher("a", SearchOptions{false, true, false}).FindAll("a") == (Hits{{0, 1}}));
}
REGISTER_TEST(test_search_matcher_whole_word);

#if REDACTOR_QUICKJS
// Regular expressions: ECMAScript syntax, a match never empty, a bad pattern
// reported and matching nothing.
void test_search_matcher_regex()
{
  SearchOptions opts;
  opts.regex = true;
  SearchMatcher m("[a-z]\\d+", opts);
  assert(m.Ok());
  assert(m.FindAll("a1 b22 c333") == (Hits{{0, 2}, {3, 3}, {7, 4}}));
  assert(m.FindAll("A1") == (Hits{{0, 2}}));  // icase by default
  opts.match_case = true;
  assert(SearchMatcher("[a-z]\\d", opts).FindAll("A1 a1") == (Hits{{3, 2}}));

  // With whole word the pattern is bounded on both sides.
  SearchOptions word;
  word.regex = true;
  word.whole_word = true;
  assert(SearchMatcher("fo.", word).FindAll("foo fox foxy") == (Hits{{0, 3}, {4, 3}}));

  // A pattern that can match nothing doesn't hang or match everywhere.
  assert(SearchMatcher("x*", opts).FindAll("abc").empty());
  assert(SearchMatcher("x*", opts).FindAll("axxb") == (Hits{{1, 2}}));

  // Zero-width matches are kept only when asked for, one per position.
  assert(SearchMatcher("^", opts).FindAll("ab\ncd").empty());
  assert(SearchMatcher("^", opts).FindAll("ab\ncd", true) == (Hits{{0, 0}, {3, 0}}));
  assert(SearchMatcher("$", opts).FindAll("ab\ncd\n", true) == (Hits{{2, 0}, {5, 0}, {6, 0}}));
  assert(SearchMatcher("\\b", opts).FindAll("ab cd", true) == (Hits{{0, 0}, {2, 0}, {3, 0}, {5, 0}}));
  assert(SearchMatcher("x*", opts).FindAll("axxb", true) == (Hits{{0, 0}, {1, 2}, {3, 0}, {4, 0}}));
  assert(SearchMatcher("^", opts).FindAll("", true) == (Hits{{0, 0}}));
  assert(SearchMatcher("^", opts).FindAll("\xC3\xA9\n\xC3\xA9", true) == (Hits{{0, 0}, {3, 0}}));

  SearchMatcher bad("(", opts);
  assert(!bad.Ok() && !bad.Error().empty());
  assert(bad.FindAll("(") .empty());
  // Plain text containing regex characters is just text.
  assert(SearchMatcher("(", SearchOptions{}).FindAll("f(x)") == (Hits{{1, 1}}));
  assert(SearchMatcher("", opts).FindAll("abc").empty());
}
REGISTER_TEST(test_search_matcher_regex);

// Run over a whole text, a regex match may span lines: \n matches a line
// break, ^ and $ match at every line's edge, and . stops at the end of a line.
void test_search_matcher_regex_multiline()
{
  SearchOptions opts;
  opts.regex = true;
  assert(SearchMatcher("a\\nb", opts).FindAll("xa\nby") == (Hits{{1, 3}}));
  assert(SearchMatcher("^b", opts).FindAll("a\nb\nab") == (Hits{{2, 1}}));
  assert(SearchMatcher("a$", opts).FindAll("a\nba\na") == (Hits{{0, 1}, {3, 1}, {5, 1}}));
  assert(SearchMatcher("a.b", opts).FindAll("a\nb").empty());
  assert(SearchMatcher("a[\\s\\S]b", opts).FindAll("a\nb") == (Hits{{0, 3}}));
  assert(SearchMatcher("(\\w+)\\n\\1", opts).Expand("go\nGo!", 0, "<$1>") == "<go>");
  // A plain query is searched across the whole text too.
  assert(SearchMatcher("a\nb", SearchOptions{}).FindAll("a\nb a b") == (Hits{{0, 3}}));
}
REGISTER_TEST(test_search_matcher_regex_multiline);

// What std::regex could not do: a pattern that backtracks without end gives
// up on time instead of hanging, a huge text doesn't overflow the stack, and
// the engine still works afterwards.
void test_search_matcher_regex_survives_hostile_input()
{
  SearchOptions opts;
  opts.regex = true;
  {
    SearchMatcher m("(a+)+$", opts);
    auto start = std::chrono::steady_clock::now();
    assert(m.FindAll("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!").empty());
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    assert(m.TimedOut());
    assert(ms < 3000);
    // Reusable after a timeout, and no longer timed out for a text it can do.
    assert(m.FindAll("aaa") == (Hits{{0, 3}}));
    assert(!m.TimedOut());
  }
  {
    // A megabyte and a pattern that spans all of it.
    std::string big;
    while (big.size() < 1000000) big += "int value = compute(12345);\n";
    SearchMatcher m("[\\s\\S]*zzz", opts);
    m.FindAll(big);  // no match, quadratic: whichever way it ends, it ends
    SearchMatcher found("compute\\((\\d+)\\);\\nint", opts);
    auto hits = found.FindAll(big);
#if defined(__OPTIMIZE__) && !defined(__SANITIZE_ADDRESS__)
    assert(!hits.empty());
#else
    // Unoptimized with sanitizers, the regex engine can use up the search's
    // 500 ms budget on a megabyte: then it says so instead of finding nothing.
    assert(!hits.empty() || found.TimedOut());
#endif
    assert(!found.FindAll(big.substr(0, 20000)).empty());
  }
}
REGISTER_TEST(test_search_matcher_regex_survives_hostile_input);

// Offsets are bytes of the UTF-8 text, whatever the characters; invalid bytes
// are searched as U+FFFD and counted as one byte each.
void test_search_matcher_regex_utf8_offsets()
{
  SearchOptions opts;
  opts.regex = true;
  // h(1) é(2) l l o(3) space w ö(2) r l d  : "w.rld" starts at byte 8, 6 bytes
  std::string text = "h\xC3\xA9llo w\xC3\xB6rld";
  assert(SearchMatcher("w.rld", opts).FindAll(text) == (Hits{{7, 6}}));
  assert(SearchMatcher("\xC3\xA9", opts).FindAll(text) == (Hits{{1, 2}}));

  // An astral character is two UTF-16 units but four bytes.
  std::string emoji = "a\xF0\x9F\x98\x80" "b c";
  assert(SearchMatcher("b", opts).FindAll(emoji) == (Hits{{5, 1}}));
  assert(SearchMatcher("a.b", opts).FindAll(emoji).empty());  // . takes half a pair
  assert(SearchMatcher("a..b", opts).FindAll(emoji) == (Hits{{0, 6}}));

  // Invalid bytes (a lone continuation, a truncated sequence) shift nothing.
  std::string bad = "x\x80y\xE2\x82 z";
  assert(SearchMatcher("z", opts).FindAll(bad) == (Hits{{6, 1}}));
  assert(SearchMatcher("y", opts).FindAll(bad) == (Hits{{2, 1}}));

  // Replacement text comes back as UTF-8, groups and all.
  SearchMatcher swap("(\\S+) (\\S+)", opts);
  assert(swap.Expand("\xC3\xA9t\xC3\xA9 soleil", 0, "$2 \xE2\x86\x92 $1") == "soleil \xE2\x86\x92 \xC3\xA9t\xC3\xA9");
}
REGISTER_TEST(test_search_matcher_regex_utf8_offsets);

// JavaScript's own syntax: lookbehind, named groups, lazy quantifiers, and
// the substitution forms of String.prototype.replace.
void test_search_matcher_regex_javascript_syntax()
{
  SearchOptions opts;
  opts.regex = true;
  assert(SearchMatcher("(?<=a)b", opts).FindAll("ab cb ab") == (Hits{{1, 1}, {7, 1}}));
  assert(SearchMatcher("<.+?>", opts).FindAll("<a><b>") == (Hits{{0, 3}, {3, 3}}));
  SearchMatcher named("(?<key>\\w+)=(?<val>\\w+)", opts);
  assert(named.Expand("k=v", 0, "$<val>=$<key>") == "v=k");
  assert(named.Expand("k=v", 0, "[$<none>]") == "[]");
  assert(named.Expand("k=v", 0, "$3 $0 $< $") == "$3 $0 $< $");
  SearchMatcher ctx("b", opts);
  assert(ctx.Expand("abc", 1, "($`|$'|$&)") == "(a|c|b)");
  // $10 is group 10 only if there are ten groups; else group 1 and a 0.
  assert(SearchMatcher("(a)", opts).Expand("a", 0, "$10") == "a0");
}
REGISTER_TEST(test_search_matcher_regex_javascript_syntax);
#endif

// .editorconfig globs: * stays in a directory, ** crosses them, ? and [..]
// take one character, {a,b} and {1..3} choose; a glob without a slash means
// the file name anywhere.
void test_editorconfig_globs()
{
  auto m = [](const char *glob, const char *path) { return EditorConfigGlobMatch(glob, path); };
  assert(m("*", "main.c") && m("*", "src/main.c"));            // no slash: any file name
  assert(m("*.c", "main.c") && m("*.c", "a/b/main.c") && !m("*.c", "main.h"));
  assert(m("Makefile", "Makefile") && m("Makefile", "sub/Makefile") && !m("Makefile", "Makefile.am"));
  assert(m("/*.c", "main.c") && !m("/*.c", "src/main.c"));       // leading slash: this directory only
  assert(m("src/*.c", "src/main.c") && !m("src/*.c", "src/a/main.c") && !m("src/*.c", "x/src/main.c"));
  assert(m("src/**.c", "src/a/b/main.c") && m("src/**.c", "src/main.c"));
  assert(m("**/gen/*.c", "gen/x.c") && m("**/gen/*.c", "a/b/gen/x.c") && !m("**/gen/*.c", "a/gen/b/x.c"));
  assert(m("?.c", "a.c") && !m("?.c", "ab.c"));
  assert(m("[ab].c", "a.c") && m("[ab].c", "b.c") && !m("[ab].c", "c.c"));
  assert(m("[a-c].c", "b.c") && !m("[a-c].c", "d.c"));
  assert(m("[!a].c", "b.c") && !m("[!a].c", "a.c"));
  assert(m("*.{js,py}", "x.py") && m("*.{js,py}", "x.js") && !m("*.{js,py}", "x.rb"));
  assert(m("*.{c,h,}", "x.") && m("{a,{b,c}}.x", "c.x"));      // empty and nested alternatives
  assert(m("v{1..3}.txt", "v2.txt") && !m("v{1..3}.txt", "v4.txt"));
  assert(m("{single}", "{single}"));                           // one choice is no choice: literal
  assert(m("a\\*b", "a*b") && !m("a\\*b", "axb"));             // an escaped star
  assert(!m("*.c", "dir.c/file"));                              // the file name is what counts
}
REGISTER_TEST(test_editorconfig_globs);

// A file's settings come from every .editorconfig above it up to one that says
// root = true, the nearest winning and later sections beating earlier ones.
void test_editorconfig_parse_and_merge()
{
  EditorConfigProps props;
  bool root = false;
  ApplyEditorConfigText(props, "# top\nroot = TRUE\n\n[*]\nindent_style = Space\nindent_size = 2\nend_of_line = LF\n"
                               "trim_trailing_whitespace = true\n\n[*.md]\ntrim_trailing_whitespace = false\n"
                               "\n[Makefile]\nindent_style = tab\n", "main.c", root);
  assert(root);
  assert(props.indent_tabs == false && props.indent_size == 2 && props.end_of_line == "lf");
  assert(props.trim_trailing_whitespace == true && !props.insert_final_newline);
  assert(!props.tab_width);

  EditorConfigProps md;
  ApplyEditorConfigText(md, "[*]\ntrim_trailing_whitespace = true\n[*.md]\ntrim_trailing_whitespace = false\n", "notes/a.md", root);
  assert(md.trim_trailing_whitespace == false);          // the later, narrower section wins

  EditorConfigProps make;
  ApplyEditorConfigText(make, "[*]\nindent_style = space\n[Makefile]\nindent_style = tab\nindent_size = tab\ntab_width = 8\n", "Makefile", root);
  assert(make.indent_tabs == true && make.indent_size == 0 && make.tab_width == 8);  // 0: "tab"

  // unset takes a setting back; unknown keys, bad values and junk lines are ignored.
  EditorConfigProps unset;
  ApplyEditorConfigText(unset, "[*]\nindent_size = 4\nindent_size = unset\nindent_style = banana\ncharset = utf-8\nnonsense\n"
                               "tab_width = x\ninsert_final_newline = true\n", "a.c", root);
  assert(!unset.indent_size && !unset.indent_tabs && !unset.tab_width && unset.insert_final_newline == true);

  // Nothing before the first section but root; keys there are not for any file.
  EditorConfigProps pre;
  ApplyEditorConfigText(pre, "indent_size = 8\nroot = false\n[*.x]\nindent_size = 3\n", "a.c", root);
  assert(!root && !pre.indent_size);
}
REGISTER_TEST(test_editorconfig_parse_and_merge);

void test_editorconfig_directory_chain()
{
  namespace fs = std::filesystem;
  fs::path base = fs::temp_directory_path() / "test_editorconfig_chain";
  fs::remove_all(base);
  fs::create_directories(base / "a" / "b");
  auto write = [](const fs::path &p, const char *text) { std::ofstream(p, std::ios::binary) << text; };
  write(base / ".editorconfig", "[*]\nindent_size = 8\nend_of_line = crlf\ninsert_final_newline = true\n");
  write(base / "a" / ".editorconfig", "[*.c]\nindent_size = 4\n");
  write(base / "a" / "b" / ".editorconfig", "[*.c]\nindent_size = 2\n");

  EditorConfigProps deep = EditorConfigFor(base / "a" / "b" / "x.c");
  assert(deep.indent_size == 2 && deep.end_of_line == "crlf" && deep.insert_final_newline == true);
  EditorConfigProps mid = EditorConfigFor(base / "a" / "y.c");
  assert(mid.indent_size == 4);
  EditorConfigProps other = EditorConfigFor(base / "a" / "z.h");
  assert(other.indent_size == 8);

  // root = true stops the climb.
  write(base / "a" / ".editorconfig", "root = true\n[*.c]\nindent_size = 4\n");
  EditorConfigProps cut = EditorConfigFor(base / "a" / "b" / "x.c");
  assert(cut.indent_size == 2 && !cut.end_of_line && !cut.insert_final_newline);
  // A directory that doesn't exist still gets the settings from above it.
  assert(EditorConfigFor(base / "nowhere" / "x.c").indent_size == 8);
  fs::remove_all(base);
}
REGISTER_TEST(test_editorconfig_directory_chain);

#if REDACTOR_QUICKJS
// A regex replacement may use the match's groups; a plain one is literal.
void test_search_matcher_expand_replacement()
{
  SearchOptions opts;
  opts.regex = true;
  SearchMatcher m("(\\w+)@(\\w+)", opts);
  assert(m.Expand("mail me@site now", 5, "$2 at $1") == "site at me");
  assert(m.Expand("mail me@site now", 5, "[$&]") == "[me@site]");
  assert(m.Expand("mail me@site now", 5, "$$1") == "$1");
  SearchMatcher plain("me", SearchOptions{});
  assert(plain.Expand("mail me@site now", 5, "$1 and $&") == "$1 and $&");
}
REGISTER_TEST(test_search_matcher_expand_replacement);
#endif

void test_rank_paths()
{
  std::vector<std::string_view> paths = {
    "src/Redactor/AgentView.cpp",
    "src/Acp/AcpClient.cpp",
    "docs/agents.md",
    "src/Redactor/RedactorApp.cpp",
    "tests/test_acp_client.cpp",
  };
  // File name prefix first (shorter first), then name contains, then path, then in-order letters.
  auto ranked = RankPaths(paths, "ag", 10);
  assert(ranked.size() == 2 && ranked[0] == 2 && ranked[1] == 0); // agents.md, AgentView.cpp
  ranked = RankPaths(paths, "client", 10);
  assert(ranked.size() == 2 && ranked[0] == 1 && ranked[1] == 4);
  ranked = RankPaths(paths, "redactor/", 10);
  assert(ranked.size() == 2);
  ranked = RankPaths(paths, "agvw", 10);
  assert(ranked.size() == 1 && ranked[0] == 0);
  assert(RankPaths(paths, "", 3).size() == 3);
  assert(RankPaths(paths, "zzz", 10).empty());
}
void test_fuzzy_match()
{
  assert(FuzzyMatch("", "anything"));
  assert(FuzzyMatch("fsw", "file_switcher"));
  assert(FuzzyMatch("gam", "beta/gamma.txt"));
  assert(!FuzzyMatch("wsf", "file_switcher"));  // order matters
  assert(!FuzzyMatch("zzz", "alpha.txt"));
  assert(!FuzzyMatch("a", ""));
  assert(FuzzyMatch("pnt", "Point"));  // the sidebar outline filter: lowercased query, mixed-case symbol
  assert(!FuzzyMatch("tpn", "Point"));
  assert(FuzzyMatch("ab", "A_B"));  // text is case-folded; the needle is already lowercase
}
void test_toast_queue()
{
  ToastQueue queue;
  int clicks = 0;
  // 1. Shown until their time is up; errors stay longer.
  queue.Show(1000, "saved");
  U64 failed = queue.Show(1000, "boom", Toast::Level::FAILED);
  queue.Expire(1000 + ToastQueue::DEFAULT_MS - 1);
  assert(queue.toasts.size() == 2);
  queue.Expire(1000 + ToastQueue::DEFAULT_MS);
  assert(queue.toasts.size() == 1 && queue.toasts[0].id == failed);
  queue.Expire(1000 + ToastQueue::FAILED_MS);
  assert(queue.toasts.empty());

  // 2. The same text refreshes the toast instead of stacking a copy.
  U64 first = queue.Show(0, "again", Toast::Level::INFO);
  assert(queue.Show(4000, "again", Toast::Level::WARN, [&] { clicks++; }) == first);
  assert(queue.toasts.size() == 1 && queue.toasts[0].level == Toast::Level::WARN);
  queue.Expire(8000);
  assert(queue.toasts.size() == 1); // its time restarted at 4000
  queue.toasts[0].on_click();
  assert(clicks == 1);

  // 3. A hovered toast doesn't run out.
  queue.Expire(20000, first);
  assert(queue.toasts.size() == 1);
  queue.Expire(20000 + ToastQueue::DEFAULT_MS);
  assert(queue.toasts.empty());

  // 4. Past the limit the oldest goes; Dismiss removes one by id.
  for (size_t i = 0; i < ToastQueue::MAX_VISIBLE + 2; i++) queue.Show(0, "t" + std::to_string(i));
  assert(queue.toasts.size() == ToastQueue::MAX_VISIBLE && queue.toasts[0].text == "t2");
  queue.Dismiss(queue.toasts[1].id);
  assert(queue.toasts.size() == ToastQueue::MAX_VISIBLE - 1 && queue.toasts[1].text == "t4");
}

void test_umka_notifications_reach_the_hook()
{
  struct Seen { ExtNotify::Level level; std::string title, message; };
  std::vector<Seen> seen;
  ExtNotify::GetHook() = [&](ExtNotify::Level level, const std::string &title, const std::string &message) {
    seen.push_back({level, title, message});
  };
  UmkaRunner runner;
  std::string script = R"(
import "commands.um"

fn run*() {
  commands::notifyInfo("A", "one")
  commands::notifyWarning("B", "two")
  commands::notifyError("C", "three")
}
)";
  assert(runner.Init("main.um", script));
  assert(UmkaHostApi::RegisterCommandsModule(runner));
  assert(runner.Compile());
  assert(runner.CallEntry("run"));
  ExtNotify::GetHook() = {};
  assert(seen.size() == 3);
  assert(seen[0].level == ExtNotify::Level::INFO && seen[0].title == "A" && seen[0].message == "one");
  assert(seen[1].level == ExtNotify::Level::WARN && seen[1].title == "B");
  assert(seen[2].level == ExtNotify::Level::FAILED && seen[2].message == "three");
}

REGISTER_TEST(test_umka_notifications_reach_the_hook);
REGISTER_TEST(test_toast_queue);
REGISTER_TEST(test_rank_paths);
REGISTER_TEST(test_fuzzy_match);

void test_scratch_arena_dynamic_chunks()
{
  // 1. Initial small capacity (64 bytes)
  ScratchArena arena(64);
  assert(arena.chunks.size() == 1);
  assert(arena.size == 64);

  // Allocate 32 bytes and write marker
  U8 *p1 = arena.Alloc(32);
  assert(p1 != nullptr);
  assert(((uintptr_t)p1 % 16) == 0);
  std::memset(p1, 0xAA, 32);

  // Allocate another 32 bytes (fits in chunk 0)
  U8 *p2 = arena.Alloc(32);
  assert(p2 != nullptr);
  assert(((uintptr_t)p2 % 16) == 0);
  assert(p2 != p1);
  std::memset(p2, 0xBB, 32);

  // Now chunk 0 is exhausted. Allocating 32 bytes forces a new chunk (#333)
  U8 *p3 = arena.Alloc(32);
  assert(p3 != nullptr);
  assert(((uintptr_t)p3 % 16) == 0);
  assert(arena.chunks.size() > 1);
  std::memset(p3, 0xCC, 32);

  // Verify p1 and p2 contents remained completely intact
  for (int i = 0; i < 32; i++) {
    assert(p1[i] == 0xAA);
    assert(p2[i] == 0xBB);
    assert(p3[i] == 0xCC);
  }

  // Large allocation far exceeding normal chunk size (256 KB)
  U8 *p_large = arena.Alloc(256 * 1024);
  assert(p_large != nullptr);
  assert(((uintptr_t)p_large % 16) == 0);
  std::memset(p_large, 0xDD, 256 * 1024);
  assert(p1[0] == 0xAA);
  assert(p_large[256 * 1024 - 1] == 0xDD);

  // Move semantics
  ScratchArena moved_arena(std::move(arena));
  assert(moved_arena.chunks.size() >= 2);
  assert(arena.chunks.empty());

  // Reset retains first chunk capacity
  moved_arena.Reset();
  assert(moved_arena.chunks.size() == 1);
  assert(moved_arena.used == 0);
  U8 *p_fresh = moved_arena.Alloc(16);
  assert(p_fresh != nullptr);
}
REGISTER_TEST(test_scratch_arena_dynamic_chunks);

void test_sqlite_stmt_raii()
{
  sqlite3 *db = nullptr;
  int rc = sqlite3_open(":memory:", &db);
  assert(rc == SQLITE_OK && db != nullptr);

  // 1. Test SqliteErrMsg on invalid SQL
  {
    SqliteErrMsg err;
    int err_rc = sqlite3_exec(db, "SELECT * FROM non_existent_table_xyz;", nullptr, nullptr, err.ptr());
    assert(err_rc != SQLITE_OK);
    assert(err.get() != nullptr);
    assert(std::string(err.get()).find("no such table") != std::string::npos);
    assert((bool)err);
  }

  // 2. Test SqliteStmt factory Prepare with invalid SQL
  {
    SqliteStmt bad_stmt = SqliteStmt::Prepare(db, "SYNTAX ERROR INVALID SQL;");
    assert(!bad_stmt);
    assert(bad_stmt.get() == nullptr);
  }

  // 3. Test SqliteStmt execution, step, reset, bindings
  {
    SqliteStmt create_stmt = SqliteStmt::Prepare(db, "CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT);");
    assert(create_stmt);
    assert(create_stmt.Step() == SQLITE_DONE);
  }

  {
    SqliteStmt insert_stmt = SqliteStmt::Prepare(db, "INSERT INTO items (id, name) VALUES (?, ?);");
    assert(insert_stmt);

    sqlite3_bind_int(insert_stmt, 1, 42);
    sqlite3_bind_text(insert_stmt, 2, "hammer", -1, SQLITE_STATIC);
    assert(insert_stmt.Step() == SQLITE_DONE);

    assert(insert_stmt.Reset() == SQLITE_OK);
    assert(insert_stmt.ClearBindings() == SQLITE_OK);

    sqlite3_bind_int(insert_stmt, 1, 99);
    sqlite3_bind_text(insert_stmt, 2, "drill", -1, SQLITE_STATIC);
    assert(insert_stmt.Step() == SQLITE_DONE);
  }

  // 4. Test move semantics
  {
    SqliteStmt stmt1 = SqliteStmt::Prepare(db, "SELECT name FROM items ORDER BY id;");
    assert(stmt1);
    SqliteStmt stmt2(std::move(stmt1));
    assert(!stmt1);
    assert(stmt2);
    assert(stmt2.Step() == SQLITE_ROW);
    assert(std::string((const char*)sqlite3_column_text(stmt2, 0)) == "hammer");

    SqliteStmt stmt3;
    stmt3 = std::move(stmt2);
    assert(!stmt2);
    assert(stmt3);
    assert(stmt3.Step() == SQLITE_ROW);
    assert(std::string((const char*)sqlite3_column_text(stmt3, 0)) == "drill");
    assert(stmt3.Step() == SQLITE_DONE);
  }

  // 5. ptr() method finalizes existing statement
  {
    SqliteStmt stmt;
    sqlite3_prepare_v2(db, "SELECT 1;", -1, stmt.ptr(), nullptr);
    assert(stmt);
    assert(stmt.Step() == SQLITE_ROW);
    // Preparing a new query via ptr() finalizes the old one
    sqlite3_prepare_v2(db, "SELECT 2;", -1, stmt.ptr(), nullptr);
    assert(stmt);
    assert(stmt.Step() == SQLITE_ROW);
    assert(sqlite3_column_int(stmt, 0) == 2);
  }

  sqlite3_close(db);
}
REGISTER_TEST(test_sqlite_stmt_raii);

void test_clipboard_raii()
{
  // Test safe Null / Empty handling
  std::string original = Clipboard::GetText();
  bool set_ok = Clipboard::SetText("redactor_test_123");
  if (set_ok) {
    assert(Clipboard::HasText());
    assert(Clipboard::GetText() == "redactor_test_123");
  }
  // Restore original if there was any
  if (!original.empty()) {
    Clipboard::SetText(original);
  }
}
REGISTER_TEST(test_clipboard_raii);

void test_ui_arena_frame_recycling()
{
  FocusManager focus = FocusManager::Create();
  UiArena arena;
  assert(arena.chunks.get() == nullptr);
  assert(arena.element_count == 0);

  // Frame 1: Build a UI that allocates across chunk boundaries (> 1024 elements)
  UiBuilderChunk *first_chunk_ptr = nullptr;
  UiBuilderChunk *second_chunk_ptr = nullptr;
  {
    UiBuilder ui = UiBuilder::BeginRoot(&focus, nullptr, 800.0f, 600.0f, &arena);
    assert(arena.chunks.get() != nullptr);
    first_chunk_ptr = arena.chunks.get();

    ui.BeginColumn();
    // Add 1200 rows to cross the 1024 element chunk boundary
    for (int i = 0; i < 1200; i++) {
      ui.BeginRow();
      ui.SetID("row_" + std::to_string(i));
      ui.SetDims(ui.DimPx(100.0f), ui.DimPx(20.0f));
      ui.End();
    }
    ui.End();
    ui.End();

    assert(arena.element_count > 1200);
    assert(arena.chunks->next.get() != nullptr);
    second_chunk_ptr = arena.chunks->next.get();

    UiBuilderResult res = ui.Leak();
    assert(res.element_count == arena.element_count);
    assert(res.root != nullptr);
    assert(res.root->child_count > 0);
  }

  // Chunks remain allocated after Frame 1 completes and ui/res leave scope
  assert(arena.chunks.get() == first_chunk_ptr);
  assert(arena.chunks->next.get() == second_chunk_ptr);

  // Frame 2: Re-run with arena - should reuse the existing chunks with 0 new chunk allocations
  {
    UiBuilder ui = UiBuilder::BeginRoot(&focus, nullptr, 800.0f, 600.0f, &arena);
    assert(arena.element_count == 1); // just root
    assert(arena.chunks.get() == first_chunk_ptr);
    assert(arena.chunks->next.get() == second_chunk_ptr);

    ui.BeginColumn();
    for (int i = 0; i < 500; i++) {
      ui.BeginRow();
      ui.SetID("row_" + std::to_string(i));
      ui.End();
    }
    ui.End();
    ui.End();

    UiBuilderResult res = ui.Leak();
    assert(res.element_count > 500 && res.element_count < 1000);
    // Chunk pointers must be identical (reused from Frame 1)
    assert(arena.chunks.get() == first_chunk_ptr);
    assert(arena.chunks->next.get() == second_chunk_ptr);
  }

  // Frame 3: Standalone UiBuilder (arena == nullptr) should work with owned_arena
  {
    UiBuilder ui = UiBuilder::BeginRoot(&focus, nullptr, 400.0f, 300.0f);
    ui.BeginRow();
    ui.SetID("standalone");
    ui.End();
    ui.End();
    UiBuilderResult res = ui.Leak();
    assert(res.element_count > 0);
    assert(res.root != nullptr);
  }

  // Test manual arena destroy
  arena.Destroy();
  assert(arena.chunks.get() == nullptr);
  assert(arena.element_count == 0);
}
REGISTER_TEST(test_ui_arena_frame_recycling);

void test_c_library_raii_wrappers()
{
  // 1. ArrayBox Make
  {
    auto arr = ArrayBox<uint8_t>::Make(64);
    assert(arr.get() != nullptr);
    assert(arr);
    for (size_t i = 0; i < 64; i++) {
      assert(arr[i] == 0); // calloc zeroed
      arr[i] = (uint8_t)(i & 0xFF);
    }
    assert(arr[10] == 10);
    // move semantics
    ArrayBox<uint8_t> moved = std::move(arr);
    assert(arr.get() == nullptr);
    assert(moved.get() != nullptr);
    assert(moved[10] == 10);
  }

  // 2. TomlRawString RAII wrapper
  {
    char *s = (char *)malloc(32);
    strcpy(s, "hello_toml");
    {
      TomlRawString raw(s);
      assert(raw);
      assert(strcmp(raw.get(), "hello_toml") == 0);
      TomlRawString moved = std::move(raw);
      assert(!raw);
      assert(moved);
      assert(strcmp(moved.get(), "hello_toml") == 0);
    } // freed here

    // TomlString conversion
    toml_value_t val = {};
    val.ok = 1;
    val.u.s = (char *)malloc(32);
    strcpy(val.u.s, "test_val");
    auto res = TomlString(val);
    assert(res.has_value());
    assert(*res == "test_val");

    // Invalid toml_value_t
    toml_value_t invalid_val = {};
    invalid_val.ok = 0;
    invalid_val.u.s = nullptr;
    auto no_res = TomlString(invalid_val);
    assert(!no_res.has_value());
  }
}
REGISTER_TEST(test_c_library_raii_wrappers);

void test_lsp_jsonrpc_refcnt_semantics()
{
  // 1. RefCnt equality operators
  {
    auto rc1 = RefCnt<std::vector<std::string>>::Make(std::vector<std::string>{"foo", "bar"});
    auto rc2 = RefCnt<std::vector<std::string>>::Make(std::vector<std::string>{"foo", "bar"});
    auto rc3 = RefCnt<std::vector<std::string>>::Make(std::vector<std::string>{"other"});
    std::vector<std::string> val{"foo", "bar"};

    assert(rc1 == rc2);
    assert(rc1 == val);
    assert(val == rc1);
    assert(rc1 != rc3);
    assert(rc3 != val);
    assert(val != rc3);
  }

  // 2. JsonRpc constructor with RefCnt args (trivial copy)
  {
    auto args = RefCnt<std::vector<std::string>>::Make(std::vector<std::string>{});
    JsonRpc rpc(args);
    assert(rpc.shared->args == args);
    assert(rpc.shared->args.get() == args.get()); // shared ownership, no deep copy!
  }

  // 3. LspClient diagnostics_by_uri with RefCnt
  {
    std::unordered_map<std::string, RefCnt<std::vector<LspDiagnostic>>> diags_by_uri;
    std::vector<LspDiagnostic> diags;
    LspDiagnostic d;
    d.msg = "test warning";
    d.severity = 2;
    diags.push_back(d);

    auto ref = RefCnt<std::vector<LspDiagnostic>>::Make(diags);
    diags_by_uri["file:///test.cpp"] = ref;

    assert(diags_by_uri.count("file:///test.cpp") == 1);
    assert(diags_by_uri["file:///test.cpp"].get() == ref.get());
    assert(diags_by_uri["file:///test.cpp"]->size() == 1);
    assert((*diags_by_uri["file:///test.cpp"])[0].msg == "test warning");
  }
}
REGISTER_TEST(test_lsp_jsonrpc_refcnt_semantics);




void test_split_lines_keep_eol()
{
  using V = std::vector<std::string_view>;
  assert((SplitLinesKeepEol("") == V{}));
  assert((SplitLinesKeepEol("a") == V{"a"}));
  assert((SplitLinesKeepEol("a\n") == V{"a\n"}));
  assert((SplitLinesKeepEol("a\nb") == V{"a\n", "b"}));
  assert((SplitLinesKeepEol("\n\n") == V{"\n", "\n"}));
}
REGISTER_TEST(test_split_lines_keep_eol);

void test_trim_space()
{
  assert(TrimSpace("") == "");
  assert(TrimSpace(" \t\r\n\v\f") == "");
  assert(TrimSpace("  a b  ") == "a b");
  assert(TrimSpace("\n x\r\n") == "x");
  assert(TrimSpace("x") == "x");
}
REGISTER_TEST(test_trim_space);

void test_join_path()
{
  assert(JoinPath("a", "b") == "a/b");
  assert(JoinPath("a/b", "c.toml") == "a/b/c.toml");
  assert(JoinPath("a/", "b") == "a/b");
  assert(JoinPath("", "b") == "b");
  assert(JoinPath("/", "b") == "/b");
  assert(JoinPath("a", "") == "a/");
  assert(JoinPath("", "") == "");
  assert(JoinPath("a", "/b") == "a//b");
  assert(JoinPath("a", "x/y") == "a/x/y");
}
REGISTER_TEST(test_join_path);

// Ignoring case, a plain query with letters past ASCII folds them too, and
// its regex characters stay literal.
void test_search_matcher_folds_case_past_ascii()
{
  SearchMatcher m("\xC4\x8D" "esko", {false, false, false});         // česko
  auto found = m.FindAll("\xC4\x8C" "ESKO \xC4\x8D" "esko");          // ČESKO česko
  assert(found.size() == 2 && found[0].first == 0 && found[1].first == 7);

  SearchMatcher literal("\xC5\xBE.(x)", {false, false, false});      // ž.(x)
  auto lit = literal.FindAll("\xC5\xBD" ".(X) \xC5\xBE" "a(x)");       // Ž.(X) ža(x)
  assert(lit.size() == 1 && lit[0].first == 0);
  assert(literal.Expand("", 0, "$1") == "$1");                       // the replacement stays literal

  SearchMatcher exact("\xC4\x8D" "esko", {true, false, false});      // match case: only česko
  assert(exact.FindAll("\xC4\x8C" "esko \xC4\x8D" "esko").size() == 1);
}
REGISTER_TEST(test_search_matcher_folds_case_past_ascii);
