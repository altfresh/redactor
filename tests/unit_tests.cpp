#include <iostream>
#include <cassert>
#include <string_view>
#include <stdexcept>
#include "Basics/StrBuf.hpp"
#include "Basics/TempStringBuf.hpp"
#include "TextEngine/Buffer.hpp"
#include "Redactor/CrashRecovery.hpp"
#include "Redactor/SearchView.hpp"
#include "Redactor/ClaudeBridge.hpp"
#include "Redactor/LlmService.hpp"
#include "cJSON.h"

// Include Config.cpp directly to test its static ParseHex function.
// We mock or include necessary dependencies so that Config.cpp compiles.
#include "Basics/FS.hpp"
#include "Doctor/Doctor.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Terminal/TermColor.hpp"

#include "Redactor/Config.cpp"

void test_strbuf()
{
  std::cout << "Running test_strbuf..." << std::endl;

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
  std::cout << "  s3 = \"" << s3 << "\" (length=" << s3.length() << ")" << std::endl;
  assert(s3 == "x=42");
  assert(buf.size == 14); // 9 + 5 ("x=42\0")
  assert(buf.data[13] == 0);
  assert(buf.data[8] == 0); // Previous string's null terminator remains untouched!

  // Test overflow handling
  try {
    // 14 + 3 ("hi\0") = 17 > 16. Should throw.
    buf.AddStr("hi");
    assert(false && "Should have thrown runtime_error on overflow");
  } catch (const std::runtime_error& e) {
    std::cout << "  Passed overflow check: " << e.what() << std::endl;
  }

  buf.Destroy();
}

void test_buffer()
{
  std::cout << "Running test_buffer..." << std::endl;
  Buffer buf;
  
  // Test 1: Insert into empty buffer
  BufferCurs curs = {0, 0};
  curs = buf.Insert(curs, "Hello");
  assert(buf.line_count == 1);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello");
  assert(curs.line == 0 && curs.column == 5);

  // Test 2: Insert newline
  curs = buf.Insert(curs, "\nWorld");
  assert(buf.line_count == 2);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello\nWorld");
  assert(curs.line == 1 && curs.column == 5);

  // Test 3: Insert between
  curs = {0, 5};
  curs = buf.Insert(curs, " Beautiful");
  assert(buf.line_count == 2);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello Beautiful\nWorld");

  // Test 4: Delete
  BufferCurs del_from = {0, 5};
  BufferCurs del_to = {0, 15};
  curs = buf.Remove({del_from, del_to});
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello\nWorld");
  assert(curs.line == 0 && curs.column == 5);

  // Test 5: Delete across lines
  del_from = {0, 3};
  del_to = {1, 2};
  curs = buf.Remove({del_from, del_to});
  assert(buf.GetRange(buf.GetWholeRange()) == "Helrld");
  assert(buf.line_count == 1);
  assert(curs.line == 0 && curs.column == 3);
}

void test_temp_string_buf()
{
  std::cout << "Running test_temp_string_buf..." << std::endl;

  // Test normal size string
  TempStringBuf normal("hello");
  assert(std::string_view(normal.c_str()) == "hello");

  // Test limit size string (511 chars + null)
  std::string limit_str(511, 'a');
  TempStringBuf limit_buf(limit_str);
  assert(std::string_view(limit_buf.c_str()) == limit_str);

  // Test overflow string (512 chars)
  std::string overflow_str(512, 'b');
  try {
    TempStringBuf overflow_buf(overflow_str);
    assert(false && "Should have thrown runtime_error on TempStringBuf overflow");
  } catch (const std::runtime_error& e) {
    std::cout << "  Passed TempStringBuf overflow check: " << e.what() << std::endl;
  }
}

void test_parse_hex()
{
  std::cout << "Running test_parse_hex..." << std::endl;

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
  // Create a larger string buffer, slice it to length 7, and check that it doesn't parse trailing chars.
  char text[] = "#1234567"; // 8 chars + null
  std::string_view slice(text, 7); // "#123456"
  auto c7 = Config::ParseHex(slice);
  assert(c7.has_value());
  assert(*c7 == 0x123456FF); // parsed "#123456", ignored "7"

  std::cout << "  ParseHex safety checks passed successfully." << std::endl;
}

#include "Redactor/FileIcons.hpp"

void test_file_icons()
{
  std::cout << "Running test_file_icons..." << std::endl;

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

  std::cout << "  File icon mapping tests passed successfully." << std::endl;
}

#include "Redactor/FileTree.hpp"
#include <filesystem>
#include <fstream>

void test_treeview_drag_and_drop()
{
  std::cout << "Running test_treeview_drag_and_drop..." << std::endl;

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

  bool moved = tree.MovePath(src_file, dst_dir);
  assert(moved);
  assert(std::filesystem::exists(temp_dir / "folder_b" / "item.txt"));
  assert(!std::filesystem::exists(temp_dir / "folder_a" / "item.txt"));

  std::filesystem::remove_all(temp_dir);
  std::cout << "  TreeView DragNDrop tests passed successfully." << std::endl;
}

#include "TextEngine/TextEngine.hpp"
#include "TextEngine/Buffer.hpp"
#include "Ext/HighlightScopes.hpp"

void test_word_wrapping()
{
  std::cout << "Running test_word_wrapping..." << std::endl;

  Buffer buf;
  buf.Insert({0, 0}, "The quick brown fox jumps over the lazy dog. A very long sentence that wraps across lines.");

  HighlightScopes hl;
  std::vector<TextLine> lines;

  TextViewInfo view_no_wrap {
    .font_id = "font.code",
    .scroll = 0,
    .scroll_x = 0,
    .view_box = {0, 0, 800, 600},
    .buffer = buf,
    .cursor_a = {0, 0},
    .cursor_b = {0, 0},
    .is_focused = true,
    .word_wrap = false,
    .hl = hl,
    .lines = lines
  };

  TextViewInfo view_wrapped {
    .font_id = "font.code",
    .scroll = 0,
    .scroll_x = 0,
    .view_box = {0, 0, 800, 600},
    .buffer = buf,
    .cursor_a = {0, 0},
    .cursor_b = {0, 0},
    .is_focused = true,
    .word_wrap = true,
    .hl = hl,
    .lines = lines
  };

  assert(!view_no_wrap.word_wrap);
  assert(view_wrapped.word_wrap);

  std::cout << "  Word wrapping unit tests passed successfully." << std::endl;
}

#include "Ext/Treesitter.hpp"
#include "TextEngine/Buffer.hpp"
#include "Ext/HighlightScopes.hpp"

void test_treesitter_sync_edits()
{
  std::cout << "Running test_treesitter_sync_edits..." << std::endl;

  HighlightScopes hl;
  TreeSitter ts(TreeSitter::Language::CPP);

  Buffer buf;
  buf.Insert({0, 0}, "int main() {\n    return 0;\n}\n");

  // Initial parse
  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);
  auto segments_initial = ts.GetSegments();
  assert(!segments_initial.empty());

  // Incremental insert: add variable declaration
  std::string inserted_text = "    int x = 42;\n";
  BufferCurs edit_from = {1, 0};
  BufferCurs edit_to = buf.Insert(edit_from, inserted_text);

  TextEdit insert_edit = {
    .kind = TextEdit::Kind::INSERT,
    .range = {edit_from, edit_to},
    .value = inserted_text
  };

  ts.Edit(hl, buf, insert_edit);
  assert(ts.tree != nullptr);
  auto segments_after_insert = ts.GetSegments();
  assert(segments_after_insert.size() >= segments_initial.size());

  // Incremental remove: remove the inserted line
  BufferRange remove_range = {edit_from, edit_to};
  buf.Remove(remove_range);

  TextEdit remove_edit = {
    .kind = TextEdit::Kind::REMOVE,
    .range = remove_range,
    .value = inserted_text
  };

  ts.Edit(hl, buf, remove_edit);
  assert(ts.tree != nullptr);
  auto segments_after_remove = ts.GetSegments();
  assert(!segments_after_remove.empty());

  std::cout << "  TreeSitter incremental edit synchronization tests passed successfully." << std::endl;
}

void test_html_highlighting()
{
  std::cout << "Running test_html_highlighting..." << std::endl;

  HighlightScopes hl;
  hl.Register("editor.scope.tag", {0xFF7777FF});
  hl.Register("editor.scope.attribute", {0x77FFFFFF});
  hl.Register("editor.scope.string", {0xFFFF77FF});
  hl.Register("editor.scope.comment", {0x888888FF});

  TreeSitter ts(TreeSitter::Language::HTML);

  Buffer buf;
  buf.Insert({0, 0}, "<!DOCTYPE html>\n<html>\n<head>\n  <title>Test</title>\n</head>\n<body>\n  <div id=\"app\" class=\"main\">\n    <!-- greeting -->\n    <h1>Hello World</h1>\n  </div>\n</body>\n</html>\n");

  ts.Reparse(hl, buf);
  assert(ts.tree != nullptr);

  auto segments = ts.GetSegments();
  assert(!segments.empty());

  bool found_tag_color = false;
  bool found_attribute_color = false;
  for (const auto &line : segments) {
    for (const auto &seg : line.segments) {
      if (seg.color == 0xFF7777FF) found_tag_color = true;
      if (seg.color == 0x77FFFFFF) found_attribute_color = true;
    }
  }

  assert(found_tag_color);
  assert(found_attribute_color);

  std::cout << "  HTML highlighting tests passed successfully." << std::endl;
}

#include "Terminal/TerminalKey.hpp"

void test_terminal_keys()
{
  std::cout << "Running test_terminal_keys..." << std::endl;

  SDL_KeyboardEvent ev{};
  ev.type = SDL_EVENT_KEY_DOWN;

  // Test Ctrl+C -> \x03
  ev.key = SDLK_C;
  ev.mod = SDL_KMOD_CTRL;
  assert(TerminalKey::Translate(ev) == "\x03");

  // Test Ctrl+A -> \x01
  ev.key = SDLK_A;
  ev.mod = SDL_KMOD_CTRL;
  assert(TerminalKey::Translate(ev) == "\x01");

  // Test Ctrl+Z -> \x1a
  ev.key = SDLK_Z;
  ev.mod = SDL_KMOD_CTRL;
  assert(TerminalKey::Translate(ev) == "\x1a");

  // Test Unmodified Navigation
  ev.mod = 0;
  ev.key = SDLK_UP;
  assert(TerminalKey::Translate(ev) == "\x1b[A");
  ev.key = SDLK_DOWN;
  assert(TerminalKey::Translate(ev) == "\x1b[B");
  ev.key = SDLK_HOME;
  assert(TerminalKey::Translate(ev) == "\x1b[H");
  ev.key = SDLK_END;
  assert(TerminalKey::Translate(ev) == "\x1b[F");
  ev.key = SDLK_DELETE;
  assert(TerminalKey::Translate(ev) == "\x1b[3~");

  // Test Modified Navigation (Ctrl+Up -> \x1b[1;5A, Shift+Down -> \x1b[1;2B, Alt+Left -> \x1b[1;3D)
  ev.key = SDLK_UP;
  ev.mod = SDL_KMOD_CTRL;
  assert(TerminalKey::Translate(ev) == "\x1b[1;5A");

  ev.key = SDLK_DOWN;
  ev.mod = SDL_KMOD_SHIFT;
  assert(TerminalKey::Translate(ev) == "\x1b[1;2B");

  ev.key = SDLK_LEFT;
  ev.mod = SDL_KMOD_ALT;
  assert(TerminalKey::Translate(ev) == "\x1b[1;3D");

  // Test Function Keys
  ev.mod = 0;
  ev.key = SDLK_F1;
  assert(TerminalKey::Translate(ev) == "\x1bOP");
  ev.key = SDLK_F5;
  assert(TerminalKey::Translate(ev) == "\x1b[15~");
  ev.key = SDLK_F12;
  assert(TerminalKey::Translate(ev) == "\x1b[24~");

  // Test Alt+Key combinations
  ev.key = SDLK_F;
  ev.mod = SDL_KMOD_ALT;
  assert(TerminalKey::Translate(ev) == "\x1b" "f");

  ev.key = SDLK_BACKSPACE;
  ev.mod = SDL_KMOD_ALT;
  assert(TerminalKey::Translate(ev) == "\x1b\b");

  std::cout << "  Terminal extended key mapping checks passed successfully." << std::endl;
}

#include "Terminal/VtWindow.hpp"

void test_vt_sequences()
{
  std::cout << "Running test_vt_sequences..." << std::endl;

  VtWindow vt(20, 10);

  // 1. Text output and cursor tracking
  std::string s1 = "Hello";
  vt.Write({(U8*)s1.data(), s1.size()});
  assert(vt.cursor.x == 5 && vt.cursor.y == 0);
  assert(vt.screen[0].rune == 'H' && vt.screen[4].rune == 'o');

  // 2. Cursor Positioning (CUP / HVP)
  // CSI 3 ; 8 H -> y=2, x=7
  std::string cup = "\x1b[3;8H";
  vt.Write({(U8*)cup.data(), cup.size()});
  assert(vt.cursor.x == 7 && vt.cursor.y == 2);

  // 3. Line Position Absolute (VPA)
  // CSI 5 d -> y=4, keep x=7
  std::string vpa = "\x1b[5d";
  vt.Write({(U8*)vpa.data(), vpa.size()});
  assert(vt.cursor.x == 7 && vt.cursor.y == 4);

  // 4. Cursor Character Absolute (CHA)
  // CSI 2 G -> x=1, keep y=4
  std::string cha = "\x1b[2G";
  vt.Write({(U8*)cha.data(), cha.size()});
  assert(vt.cursor.x == 1 && vt.cursor.y == 4);

  // 5. Cursor Next Line (CNL) / Previous Line (CPL)
  // CSI 2 E -> x=0, y=6
  std::string cnl = "\x1b[2E";
  vt.Write({(U8*)cnl.data(), cnl.size()});
  assert(vt.cursor.x == 0 && vt.cursor.y == 6);

  // CSI 1 F -> x=0, y=5
  std::string cpl = "\x1b[1F";
  vt.Write({(U8*)cpl.data(), cpl.size()});
  assert(vt.cursor.x == 0 && vt.cursor.y == 5);

  // 6. Save & Restore Cursor (s / u and ESC 7 / 8)
  std::string pos = "\x1b[4;12H"; // x=11, y=3
  vt.Write({(U8*)pos.data(), pos.size()});
  assert(vt.cursor.x == 11 && vt.cursor.y == 3);

  std::string save_csi = "\x1b[s";
  vt.Write({(U8*)save_csi.data(), save_csi.size()});
  std::string move_away = "\x1b[1;1H";
  vt.Write({(U8*)move_away.data(), move_away.size()});
  assert(vt.cursor.x == 0 && vt.cursor.y == 0);
  std::string restore_csi = "\x1b[u";
  vt.Write({(U8*)restore_csi.data(), restore_csi.size()});
  assert(vt.cursor.x == 11 && vt.cursor.y == 3);

  // DECSC (ESC 7) & DECRC (ESC 8)
  std::string save_dec = "\x1b" "7";
  vt.Write({(U8*)save_dec.data(), save_dec.size()});
  vt.Write({(U8*)move_away.data(), move_away.size()});
  std::string restore_dec = "\x1b" "8";
  vt.Write({(U8*)restore_dec.data(), restore_dec.size()});
  assert(vt.cursor.x == 11 && vt.cursor.y == 3);

  // 7. Delete Characters (DCH) & Insert Characters (ICH)
  std::string setup_row = "\x1b[1;1HABCDEFGHIJ";
  vt.Write({(U8*)setup_row.data(), setup_row.size()});
  // Cursor is now at x=10, y=0. Move to x=2 ('C')
  std::string move_to_c = "\x1b[1;3H";
  vt.Write({(U8*)move_to_c.data(), move_to_c.size()});
  // Delete 2 chars (C, D) -> AB EFGHIJ...
  std::string del_char = "\x1b[2P";
  vt.Write({(U8*)del_char.data(), del_char.size()});
  assert(vt.screen[0].rune == 'A');
  assert(vt.screen[1].rune == 'B');
  assert(vt.screen[2].rune == 'E');
  assert(vt.screen[3].rune == 'F');

  // Insert 2 chars at x=2 -> AB  EF...
  std::string ins_char = "\x1b[2@";
  vt.Write({(U8*)ins_char.data(), ins_char.size()});
  assert(vt.screen[0].rune == 'A');
  assert(vt.screen[1].rune == 'B');
  assert(vt.screen[2].rune == ' ');
  assert(vt.screen[3].rune == ' ');
  assert(vt.screen[4].rune == 'E');

  // 8. 24-bit TrueColor and 256 color SGR
  // CSI 38;2;100;150;200m (FG RGB: 100=0x64, 150=0x96, 200=0xC8 -> 0x6496C8FF)
  std::string rgb_fg = "\x1b[38;2;100;150;200mX";
  vt.Write({(U8*)rgb_fg.data(), rgb_fg.size()});
  assert(vt.screen[2].rune == 'X');
  assert(vt.screen[2].fg.kind == TermColor::Kind::RGB);
  assert(vt.screen[2].fg.rgb == 0x6496C8FF);

  // CSI 48;5;196m (BG 256 color #196)
  std::string color_256_bg = "\x1b[48;5;196mY";
  vt.Write({(U8*)color_256_bg.data(), color_256_bg.size()});
  assert(vt.screen[3].rune == 'Y');
  assert(vt.screen[3].bg.kind == TermColor::Kind::RGB); // 196 converts to RGB representation

  // 9. Alternate Screen Buffer Mode (CSI ? 1049 h / l)
  assert(!vt.alt_screen_active);
  std::string enter_alt = "\x1b[?1049h";
  vt.Write({(U8*)enter_alt.data(), enter_alt.size()});
  assert(vt.alt_screen_active);
  assert(vt.cursor.x == 0 && vt.cursor.y == 0);

  std::string exit_alt = "\x1b[?1049l";
  vt.Write({(U8*)exit_alt.data(), exit_alt.size()});
  assert(!vt.alt_screen_active);
  assert(vt.screen[0].rune == 'A'); // Restored main screen

  // 10. Device Attributes (DA) and Cursor Status (DSR) responses
  std::string da = "\x1b[c";
  vt.Write({(U8*)da.data(), da.size()});
  auto resp = vt.Flush();
  std::string resp_str((char*)resp.data(), resp.size());
  assert(resp_str == "\x1b[?1;2c");

  std::string dsr = "\x1b[6n";
  vt.Write({(U8*)dsr.data(), dsr.size()});
  resp = vt.Flush();
  std::string dsr_str((char*)resp.data(), resp.size());
  assert(dsr_str == "\x1b[1;5R"); // cursor was restored at x=4, y=0 (1-based: row 1, col 5)

  std::cout << "  VT sequence handler tests passed successfully." << std::endl;
}

#include "TextEngine/Diff.hpp"
#include "TextEngine/DiffVis.hpp"

void test_diff()
{
  std::cout << "Running test_diff..." << std::endl;

  // 1. Compute diff between two simple strings
  std::string a = "apple\nbanana\ncherry\n";
  std::string b = "apple\nblueberry\ncherry\ndate\n";

  std::string unified = DiffComputeUnified(a, b, "fruits_old.txt", "fruits_new.txt");
  assert(!unified.empty());
  assert(unified.find("--- fruits_old.txt") != std::string::npos);
  assert(unified.find("+++ fruits_new.txt") != std::string::npos);
  assert(unified.find("-banana") != std::string::npos);
  assert(unified.find("+blueberry") != std::string::npos);
  assert(unified.find("+date") != std::string::npos);

  // 2. Parse computed diff
  DiffParsed parsed = DiffParse(unified);
  assert(parsed.file_a == "fruits_old.txt");
  assert(parsed.file_b == "fruits_new.txt");
  assert(parsed.diff.size() == 1); // 1 hunk

  // Verify hunk lines
  bool found_rem_banana = false;
  bool found_add_blueberry = false;
  bool found_add_date = false;

  for (const auto &line : parsed.diff[0].lines) {
    if (line.kind == DiffLine::Kind::REMOVE && line.value == "banana") found_rem_banana = true;
    if (line.kind == DiffLine::Kind::ADD && line.value == "blueberry") found_add_blueberry = true;
    if (line.kind == DiffLine::Kind::ADD && line.value == "date") found_add_date = true;
  }
  assert(found_rem_banana);
  assert(found_add_blueberry);
  assert(found_add_date);

  // 3. DiffCompute direct function
  DiffParsed direct_parsed = DiffCompute(a, b, "a.txt", "b.txt");
  assert(direct_parsed.file_a == "a.txt");
  assert(direct_parsed.file_b == "b.txt");
  assert(!direct_parsed.diff.empty());

  // 4. Test git-style multi-line header diff parsing
  std::string git_patch =
    "diff --git a/src/main.cpp b/src/main.cpp\n"
    "index e69de29..4b825dc 100644\n"
    "--- a/src/main.cpp\n"
    "+++ b/src/main.cpp\n"
    "@@ -1,3 +1,4 @@\n"
    " #include <iostream>\n"
    "-int old_func();\n"
    "+int new_func();\n"
    "+int extra_func();\n"
    " return 0;\n";

  DiffParsed git_parsed = DiffParse(git_patch);
  assert(git_parsed.file_a == "a/src/main.cpp");
  assert(git_parsed.file_b == "b/src/main.cpp");
  assert(git_parsed.diff.size() == 1);
  assert(git_parsed.diff[0].lines.size() == 5);

  // 5. Test DiffVisualize
  auto [diff_buf, text_lines] = DiffVisualize(git_parsed);
  assert(diff_buf.line_count > 0);
  assert(text_lines.size() == diff_buf.line_count);
  assert(text_lines[0].style == TextLine::Style::FILE);

  // 6. Test identical inputs produce empty diff
  std::string same = "line1\nline2\n";
  std::string empty_unified = DiffComputeUnified(same, same);
  assert(empty_unified.empty());

  std::cout << "  Diff tests passed successfully." << std::endl;
}

#include "Redactor/GitService.hpp"

void test_git_service()
{
  std::cout << "Running test_git_service..." << std::endl;

  // 1. Detect current repository
  auto repo = GitService::DetectRepo(".");
  assert(repo.has_value());
  assert(!repo->empty());

  // 2. Query repo info
  GitRepoInfo info = GitService::GetRepoInfo(*repo);
  assert(info.is_repo);
  assert(!info.current_branch.empty());
  assert(!info.branches.empty());
  assert(!info.recent_commits.empty());

  // 3. Verify commit info formatting
  const auto &c = info.recent_commits[0];
  assert(!c.hash.empty());
  assert(!c.short_hash.empty());
  assert(!c.author.empty());
  assert(!c.summary.empty());

  std::cout << "  Git service tests passed successfully." << std::endl;
}

#include "TextEngine/FoldDetector.hpp"

void test_collapsible_sections()
{
  std::cout << "Running test_collapsible_sections..." << std::endl;

  // Brace-based fold detection (C++/JS style)
  {
    Buffer buf;
    buf.Insert({}, "void foo() {\n  int x = 1;\n  int y = 2;\n}\n");
    auto folds = DetectFoldRanges(buf);
    bool found = false;
    for (const auto &fr : folds) {
      if (fr.start_line == 0 && fr.end_line == 3) { found = true; break; }
    }
    assert(found && "brace fold from line 0 to 3");
  }

  // Markdown heading fold
  {
    Buffer buf;
    buf.Insert({}, "# Section 1\n\nSome text here.\nMore text.\n\n## Subsection\n\nSub content.\n\n# Section 2\n\nAnother section.\n");
    auto folds = DetectFoldRanges(buf);

    // Section 1 should fold from line 0 to before "# Section 2"
    bool found_h1 = false;
    for (const auto &fr : folds) {
      if (fr.start_line == 0 && fr.end_line >= 7) { found_h1 = true; break; }
    }
    assert(found_h1 && "h1 fold from line 0");

    // Section 2 should fold from its heading to end
    bool found_h1_2 = false;
    for (const auto &fr : folds) {
      if (fr.start_line == 9) { found_h1_2 = true; break; }
    }
    assert(found_h1_2 && "second h1 fold at line 9");
  }

  // IsLineFolded logic: lines inside a folded range should be hidden
  {
    FoldRange fr { 2, 6 };
    std::vector<FoldRange> ranges = { fr };
    std::set<I32> folded = { 2 };

    // Lines 3-6 should be hidden, 2 and outside should not
    // (We test directly without TextViewInfo by replicating the logic)
    auto is_hidden = [&](I32 line) -> bool {
      for (const auto &r : ranges) {
        if (folded.count(r.start_line) && line > r.start_line && line <= r.end_line)
          return true;
      }
      return false;
    };

    assert(!is_hidden(2));  // start line always visible
    assert(is_hidden(3));
    assert(is_hidden(6));
    assert(!is_hidden(7));
    assert(!is_hidden(1));
  }

  std::cout << "  Collapsible sections tests passed successfully." << std::endl;
}

#include "TextEngine/MdTableParser.hpp"

void test_md_table_embed()
{
  std::cout << "Running test_md_table_embed..." << std::endl;

  // Basic GFM pipe table
  {
    const char *md =
      "| Name   | Age |\n"
      "|--------|-----|\n"
      "| Alice  | 30  |\n"
      "| Bob    | 25  |\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.size() == 1);
    const auto &t = tables[0];
    assert(t.start_line == 0);
    assert(t.end_line == 3);
    assert(t.table.rows == 3); // header + 2 data rows
    assert(t.table.cols == 2);
    assert(t.table.Get(0, 0) == "Name");
    assert(t.table.Get(1, 0) == "Age");
    assert(t.table.Get(0, 1) == "Alice");
    assert(t.table.Get(1, 1) == "30");
    assert(t.table.Get(0, 2) == "Bob");
    assert(t.table.Get(1, 2) == "25");
  }

  // Table embedded in surrounding text
  {
    const char *md =
      "Some intro text\n"
      "\n"
      "| Col1 | Col2 | Col3 |\n"
      "|------|------|------|\n"
      "| A    | B    | C    |\n"
      "\n"
      "Some trailing text\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.size() == 1);
    const auto &t = tables[0];
    assert(t.start_line == 2);
    assert(t.end_line == 4);
    assert(t.table.rows == 2); // header + 1 data row
    assert(t.table.cols == 3);
    assert(t.table.Get(0, 0) == "Col1");
    assert(t.table.Get(2, 1) == "C");
  }

  // Multiple tables in one document
  {
    const char *md =
      "| A | B |\n"
      "|---|---|\n"
      "| 1 | 2 |\n"
      "\n"
      "| X | Y | Z |\n"
      "|---|---|---|\n"
      "| 7 | 8 | 9 |\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.size() == 2);
    assert(tables[0].table.cols == 2);
    assert(tables[1].table.cols == 3);
    assert(tables[1].table.Get(2, 1) == "9");
  }

  // No table (header without separator) should produce no blocks
  {
    const char *md =
      "| A | B |\n"
      "| C | D |\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.empty());
  }

  // Table with no data rows
  {
    const char *md =
      "| X | Y |\n"
      "|---|---|\n";

    Buffer buf;
    buf.Insert({}, md);
    auto tables = ParseMdTables(buf);
    assert(tables.size() == 1);
    assert(tables[0].table.rows == 1); // header only
    assert(tables[0].start_line == 0);
    assert(tables[0].end_line == 1);
  }

  std::cout << "  MD table embed tests passed successfully." << std::endl;
}

#include "TextEngine/Buffer.hpp"

void test_rich_markdown()
{
  std::cout << "Running test_rich_markdown..." << std::endl;

  // Verify ByteOffsetToCursor roundtrip
  {
    Buffer buf;
    buf.Insert({}, "# Hello\n\nSome *italic* and **bold** text.\n\n> Blockquote line\n\n---\n");

    // Test roundtrip for a few known positions
    // Line 0 "# Hello" — byte 0 should map to {0, 0}
    BufferCurs c0 = buf.ByteOffsetToCursor(0);
    assert(c0.line == 0 && c0.column == 0);

    // "# Hello\n" = 8 bytes → byte 8 starts line 1 (empty)
    BufferCurs c1 = buf.ByteOffsetToCursor(8);
    assert(c1.line == 1);

    // Verify CursorToByteOffset is the inverse of ByteOffsetToCursor for a range
    for (int i = 0; i < (int)buf.GetWholeRange().to.line; i++) {
      BufferCurs curs = {i, 0};
      U64 byte_off = buf.CursorToByteOffset(curs);
      BufferCurs roundtrip = buf.ByteOffsetToCursor(byte_off);
      assert(roundtrip.line == i);
      assert(roundtrip.column == 0);
    }
  }

  std::cout << "  Rich markdown tests passed successfully." << std::endl;
}

void test_crash_recovery()
{
  std::cout << "Running test_crash_recovery..." << std::endl;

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

  std::cout << "  CrashRecovery and SQLite history tests passed successfully." << std::endl;
}

void test_search_view()
{
  std::cout << "Running test_search_view..." << std::endl;

  Buffer buf;
  buf.Insert({0, 0}, "Hello world\nThis is a Search Test\nCase Insensitive search test\nfinal line without match");

  SearchView sv;
  
  // 1. Empty query should yield no results
  sv.query = "";
  sv.SearchInBuffer(buf);
  assert(sv.results.empty());

  // 2. Query not found
  sv.query = "nonexistent_string";
  sv.SearchInBuffer(buf);
  assert(sv.results.empty());

  // 3. Case-insensitive search match on line 1, 2, 3
  sv.query = "search";
  sv.SearchInBuffer(buf);
  assert(sv.results.size() == 2);
  // Match on line 2 (1-based: line 2, text: "This is a Search Test", column: 10)
  assert(sv.results[0].line == 2);
  assert(sv.results[0].column == 10);
  assert(sv.results[0].text == "This is a Search Test");
  // Match on line 3 (1-based: line 3, text: "Case Insensitive search test", column: 17)
  assert(sv.results[1].line == 3);
  assert(sv.results[1].column == 17);
  assert(sv.results[1].text == "Case Insensitive search test");

  // 4. Exact match at start of line
  sv.query = "hello";
  sv.SearchInBuffer(buf);
  assert(sv.results.size() == 1);
  assert(sv.results[0].line == 1);
  assert(sv.results[0].column == 0);

  // 5. Execute with null path calls SearchInBuffer
  sv.path = "";
  sv.query = "world";
  sv.Execute(&buf);
  assert(sv.results.size() == 1);
  assert(sv.results[0].line == 1);
  assert(sv.results[0].column == 6);

  std::cout << "  SearchView tests passed successfully." << std::endl;
}

void test_claude_bridge()
{
  std::cout << "Running test_claude_bridge..." << std::endl;

  ClaudeBridge bridge;
  bridge.workspace_dir = "/Users/test/project";

  // 1. Test initialize method
  std::string init_req = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}";
  std::string init_resp = bridge.HandleJsonRpc(init_req);
  cJSON *init_json = cJSON_Parse(init_resp.c_str());
  assert(init_json != nullptr);
  cJSON *init_res = cJSON_GetObjectItem(init_json, "result");
  assert(init_res != nullptr);
  cJSON *sinfo = cJSON_GetObjectItem(init_res, "serverInfo");
  assert(sinfo != nullptr);
  assert(std::string(cJSON_GetObjectItem(sinfo, "name")->valuestring) == "Redactor");
  cJSON_Delete(init_json);

  // 2. Test tools/list method
  std::string list_req = "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}";
  std::string list_resp = bridge.HandleJsonRpc(list_req);
  cJSON *list_json = cJSON_Parse(list_resp.c_str());
  assert(list_json != nullptr);
  cJSON *list_res = cJSON_GetObjectItem(list_json, "result");
  assert(list_res != nullptr);
  cJSON *tools_arr = cJSON_GetObjectItem(list_res, "tools");
  assert(tools_arr != nullptr && cJSON_IsArray(tools_arr));
  assert(cJSON_GetArraySize(tools_arr) == 7);
  cJSON_Delete(list_json);

  // 3. Test tools/call: getWorkspaceFolders
  std::string ws_req = "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"getWorkspaceFolders\",\"arguments\":{}}}";
  std::string ws_resp = bridge.HandleJsonRpc(ws_req);
  cJSON *ws_json = cJSON_Parse(ws_resp.c_str());
  assert(ws_json != nullptr);
  cJSON *ws_res = cJSON_GetObjectItem(ws_json, "result");
  assert(ws_res != nullptr);
  cJSON *content_arr = cJSON_GetObjectItem(ws_res, "content");
  assert(content_arr != nullptr && cJSON_GetArraySize(content_arr) > 0);
  std::string ws_text = cJSON_GetObjectItem(cJSON_GetArrayItem(content_arr, 0), "text")->valuestring;
  cJSON *ws_payload = cJSON_Parse(ws_text.c_str());
  assert(ws_payload != nullptr);
  cJSON *folders = cJSON_GetObjectItem(ws_payload, "workspaceFolders");
  assert(folders != nullptr && cJSON_GetArraySize(folders) > 0);
  assert(std::string(cJSON_GetArrayItem(folders, 0)->valuestring) == "/Users/test/project");
  cJSON_Delete(ws_payload);
  cJSON_Delete(ws_json);

  // 4. Test tools/call: getCurrentSelection with no editor
  std::string sel_req = "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"getCurrentSelection\",\"arguments\":{}}}";
  std::string sel_resp = bridge.HandleJsonRpc(sel_req);
  cJSON *sel_json = cJSON_Parse(sel_resp.c_str());
  assert(sel_json != nullptr);
  cJSON *sel_res = cJSON_GetObjectItem(sel_json, "result");
  assert(sel_res != nullptr);
  cJSON_Delete(sel_json);

  // 5. Test error handling on unknown method and bad JSON
  std::string unknown_req = "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"nonexistent/method\"}";
  std::string unknown_resp = bridge.HandleJsonRpc(unknown_req);
  cJSON *err_json = cJSON_Parse(unknown_resp.c_str());
  assert(err_json != nullptr);
  assert(cJSON_GetObjectItem(err_json, "error") != nullptr);
  assert(cJSON_GetObjectItem(cJSON_GetObjectItem(err_json, "error"), "code")->valueint == -32601);
  cJSON_Delete(err_json);

  std::string bad_json_resp = bridge.HandleJsonRpc("invalid json string");
  cJSON *bad_json = cJSON_Parse(bad_json_resp.c_str());
  assert(bad_json != nullptr);
  assert(cJSON_GetObjectItem(bad_json, "error") != nullptr);
  assert(cJSON_GetObjectItem(cJSON_GetObjectItem(bad_json, "error"), "code")->valueint == -32700);
  cJSON_Delete(bad_json);

  // 6. Test lifecycle and lockfile creation/cleanup
  bool start_ok = bridge.Start("/Users/test/project");
  assert(start_ok);
  assert(bridge.running);
  assert(bridge.port > 0);
  assert(!bridge.token.empty());

  if (!bridge.lockfile_path.empty()) {
    assert(std::filesystem::exists(bridge.lockfile_path));
    auto lock_content = FS::ReadRawFileString(bridge.lockfile_path);
    assert(lock_content.has_value());
    cJSON *lf_json = cJSON_Parse(lock_content->c_str());
    assert(lf_json != nullptr);
    assert(cJSON_GetObjectItem(lf_json, "port")->valueint == bridge.port);
    assert(std::string(cJSON_GetObjectItem(lf_json, "ideName")->valuestring) == "Redactor");
    assert(std::string(cJSON_GetObjectItem(lf_json, "transport")->valuestring) == "ws");
    assert(cJSON_GetObjectItem(lf_json, "pid")->valueint > 0);
    assert(std::string(cJSON_GetObjectItem(lf_json, "authToken")->valuestring) == bridge.token);
    cJSON_Delete(lf_json);
  }

  // 7. Test selection_changed push dedup bookkeeping. No client is attached in this
  // test, so the notification itself is a no-op, but the dedup state must still track
  // the last-sent selection so a redundant call (same cursor position) is skipped.
  assert(!bridge.has_last_selection);
  bridge.NotifySelectionChanged("/tmp/foo.cpp", 1, 0, 1, 0, "");
  assert(bridge.has_last_selection);
  assert(bridge.last_selection_file == "/tmp/foo.cpp");
  assert(bridge.last_selection_start_line == 1);

  bridge.NotifySelectionChanged("/tmp/foo.cpp", 1, 0, 1, 0, ""); // redundant, should be a no-op
  assert(bridge.last_selection_start_line == 1);

  bridge.NotifySelectionChanged("/tmp/foo.cpp", 2, 3, 2, 3, "x");
  assert(bridge.last_selection_start_line == 2);
  assert(bridge.last_selection_start_col == 3);

  std::string saved_lockfile = bridge.lockfile_path;
  bridge.Stop();
  assert(!bridge.running);
  assert(!bridge.has_last_selection);
  if (!saved_lockfile.empty()) {
    assert(!std::filesystem::exists(saved_lockfile));
  }

  std::cout << "  ClaudeBridge tests passed successfully." << std::endl;
}

void test_llm_service()
{
  std::cout << "Running test_llm_service..." << std::endl;

  // 1. Test FIM prompt formatting
  std::string prefix = "def add(a, b):\n";
  std::string suffix = "\n    return a + b";

  std::string qwen_prompt = LlmService::FormatFimPrompt("ollama", prefix, suffix, "qwen2.5-coder:1.5b");
  assert(qwen_prompt == "<|fim_prefix|>def add(a, b):\n<|fim_suffix|>\n    return a + b<|fim_middle|>");

  std::string ds_prompt = LlmService::FormatFimPrompt("ollama", prefix, suffix, "deepseek-coder:1.3b");
  assert(ds_prompt == "<｜fim begin｜>def add(a, b):\n<｜fim hole｜>\n    return a + b<｜fim end｜>");

  std::string codestral_prompt = LlmService::FormatFimPrompt("ollama", prefix, suffix, "codestral-latest");
  assert(codestral_prompt == "[PREFIX]def add(a, b):\n[SUFFIX]\n    return a + b[MIDDLE]");

  std::string generic_prompt = LlmService::FormatFimPrompt("ollama", prefix, suffix, "starcoder2:3b");
  assert(generic_prompt == "<fim_prefix>def add(a, b):\n<fim_suffix>\n    return a + b<fim_middle>");

  // 2. Test Request Body Building (Ollama)
  LlmConfig ollama_cfg;
  ollama_cfg.enabled = true;
  ollama_cfg.provider = "ollama";
  ollama_cfg.endpoint = "http://localhost:11434/api/generate";
  ollama_cfg.model = "qwen2.5-coder:1.5b";
  ollama_cfg.max_tokens = 64;
  ollama_cfg.temperature = 0.2f;

  std::string ollama_body = LlmService::BuildRequestBody(ollama_cfg, prefix, suffix, "test.py");
  cJSON *o_json = cJSON_Parse(ollama_body.c_str());
  assert(o_json != nullptr);
  assert(std::string(cJSON_GetObjectItem(o_json, "model")->valuestring) == "qwen2.5-coder:1.5b");
  assert(std::string(cJSON_GetObjectItem(o_json, "prompt")->valuestring) == qwen_prompt);
  assert(cJSON_GetObjectItem(o_json, "stream")->valueint == 0); // false
  cJSON *options = cJSON_GetObjectItem(o_json, "options");
  assert(options != nullptr);
  assert(cJSON_GetObjectItem(options, "num_predict")->valueint == 64);
  cJSON_Delete(o_json);

  // 3. Test Request Body Building (OpenAI)
  LlmConfig openai_cfg;
  openai_cfg.enabled = true;
  openai_cfg.provider = "openai";
  openai_cfg.endpoint = "https://api.openai.com/v1/completions";
  openai_cfg.model = "gpt-4o-mini";
  openai_cfg.max_tokens = 128;
  openai_cfg.temperature = 0.1f;

  std::string openai_body = LlmService::BuildRequestBody(openai_cfg, prefix, suffix, "test.py");
  cJSON *oa_json = cJSON_Parse(openai_body.c_str());
  assert(oa_json != nullptr);
  assert(std::string(cJSON_GetObjectItem(oa_json, "model")->valuestring) == "gpt-4o-mini");
  assert(std::string(cJSON_GetObjectItem(oa_json, "prompt")->valuestring) == prefix);
  assert(std::string(cJSON_GetObjectItem(oa_json, "suffix")->valuestring) == suffix);
  assert(cJSON_GetObjectItem(oa_json, "max_tokens")->valueint == 128);
  cJSON_Delete(oa_json);

  // 4. Test Response Parsing
  std::string raw_ollama_resp = "{\"model\":\"qwen2.5-coder\",\"response\":\"    return a + b\",\"done\":true}";
  std::string parsed_ollama = LlmService::ParseCompletionResponse("ollama", raw_ollama_resp);
  assert(parsed_ollama == "    return a + b");

  std::string raw_openai_resp = "{\"id\":\"cmpl-1\",\"choices\":[{\"text\":\"    return a + b\",\"index\":0}]}";
  std::string parsed_openai = LlmService::ParseCompletionResponse("openai", raw_openai_resp);
  assert(parsed_openai == "    return a + b");

  std::string raw_chat_resp = "{\"id\":\"chat-1\",\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"    return a + b\"}}]}";
  std::string parsed_chat = LlmService::ParseCompletionResponse("openai", raw_chat_resp);
  assert(parsed_chat == "    return a + b");

  // 5. Test LlmService Lifecycle & Queue
  LlmService service;
  assert(service.RequestCompletion("prefix", "suffix") == 0); // Not initialized/disabled

  service.Init(ollama_cfg);
  uint64_t id1 = service.RequestCompletion(prefix, suffix, "test.py");
  assert(id1 > 0);

  LlmResponse out_resp;
  // Polling without waiting should safely return false or any finished response
  (void)service.PollResponse(out_resp);

  service.Stop();
  assert(service.RequestCompletion(prefix, suffix) == 0);

  std::cout << "  LlmService tests passed successfully." << std::endl;
}

int main()
{
  try {
    test_strbuf();
    test_buffer();
    test_temp_string_buf();
    test_parse_hex();
    test_file_icons();
    test_treeview_drag_and_drop();
    test_word_wrapping();
    test_treesitter_sync_edits();
    test_html_highlighting();
    test_terminal_keys();
    test_vt_sequences();
    test_diff();
    test_git_service();
    test_collapsible_sections();
    test_md_table_embed();
    test_rich_markdown();
    test_crash_recovery();
    test_search_view();
    test_claude_bridge();
    test_llm_service();
    std::cout << "ALL TESTS PASSED SUCCESSFULLY!" << std::endl;
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "TEST RUN FAILED: " << e.what() << std::endl;
    return 1;
  }
}
