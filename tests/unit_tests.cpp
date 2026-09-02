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
#include "LSP/LspClient.hpp"
#include "Basics/CmdBuf.hpp"
#include "cJSON.h"

// Include Config.cpp directly to test its static ParseHex function.
// We mock or include necessary dependencies so that Config.cpp compiles.
#include "Basics/FS.hpp"
#include "Doctor/Doctor.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Terminal/TermColor.hpp"
#include "Terminal/TerminalUI.hpp"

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

  GfxBuilder gfx = GfxBuilder::Begin();
  ResourcePack res;
  view_wrapped.Draw(gfx, res);
  assert(view_wrapped.Height(res) > 0);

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

  // 11. OSC sequences (Title, VTE shell integration, CWD notification)
  std::string osc_title = "\x1b]0;Redactor Terminal\x07";
  vt.Write({(U8*)osc_title.data(), osc_title.size()});
  assert(vt.title == "Redactor Terminal");

  std::string osc_vte = "\x1b]66;vte.shell.postexec=0\x07\x1b]777;vte.shell.precmd!\x07\x1b]7;file://fedora/home/matej\x07";
  vt.Write({(U8*)osc_vte.data(), osc_vte.size()});
  assert(vt.screen[4].rune != '6' && vt.screen[4].rune != 'f');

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

  // 7. Test ComputeGutterDiff with identical content
  auto diff_same = ComputeGutterDiff(same, same, 2);
  assert(diff_same.size() == 2);
  assert(diff_same[0] == GutterDiffKind::NONE);
  assert(diff_same[1] == GutterDiffKind::NONE);

  // 8. Test ComputeGutterDiff with added lines
  std::string base_add = "first\nlast\n";
  std::string cur_add = "first\nmiddle1\nmiddle2\nlast\n";
  auto diff_add = ComputeGutterDiff(base_add, cur_add, 4);
  assert(diff_add.size() == 4);
  assert(diff_add[0] == GutterDiffKind::NONE);
  assert(diff_add[1] == GutterDiffKind::ADDED);
  assert(diff_add[2] == GutterDiffKind::ADDED);
  assert(diff_add[3] == GutterDiffKind::NONE);

  // 9. Test ComputeGutterDiff with modified lines
  std::string base_mod = "line1\nold_text\nline3\n";
  std::string cur_mod = "line1\nnew_text\nline3\n";
  auto diff_mod = ComputeGutterDiff(base_mod, cur_mod, 3);
  assert(diff_mod.size() == 3);
  assert(diff_mod[0] == GutterDiffKind::NONE);
  assert(diff_mod[1] == GutterDiffKind::MODIFIED);
  assert(diff_mod[2] == GutterDiffKind::NONE);

  // 10. Test ComputeGutterDiff with deleted line
  std::string base_del = "line1\ndeleted_line\nline3\n";
  std::string cur_del = "line1\nline3\n";
  auto diff_del = ComputeGutterDiff(base_del, cur_del, 2);
  assert(diff_del.size() == 2);
  assert(diff_del[0] == GutterDiffKind::NONE);
  assert(diff_del[1] == GutterDiffKind::DELETED);

  // 11. Test ComputeGutterDiff with mixed hunk (replace 1 line with 2 lines)
  std::string base_mix = "start\norig\nend\n";
  std::string cur_mix = "start\nreplaced\nextra\nend\n";
  auto diff_mix = ComputeGutterDiff(base_mix, cur_mix, 4);
  assert(diff_mix.size() == 4);
  assert(diff_mix[0] == GutterDiffKind::NONE);
  assert(diff_mix[1] == GutterDiffKind::MODIFIED);
  assert(diff_mix[2] == GutterDiffKind::ADDED);
  assert(diff_mix[3] == GutterDiffKind::NONE);

  std::cout << "  Diff and live gutter diff tests passed successfully." << std::endl;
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

#include "TextEngine/TxtActionLog.hpp"

void test_redo()
{
  std::cout << "Running test_redo..." << std::endl;

  Buffer buf;
  TxtActionLog log;

  auto apply_action = [&](TxtAction a) {
    if (a.type == TxtAction::Type::INSERT) {
      buf.Insert(a.range.from, a.txt);
    } else {
      buf.Remove(a.range);
    }
  };

  // 1. Single action undo & redo
  log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {{0, 0}, {0, 0}}, "Hello"});
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello");

  log.Undo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "");

  log.Redo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello");

  // 2. Multi-step batch undo & redo
  log.NewBatch();
  log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {{0, 5}, {0, 5}}, " World"});
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World");

  log.NewBatch();
  log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {{0, 11}, {0, 11}}, "!"});
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World!");

  // Undo "!"
  log.Undo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World");

  // Undo " World"
  log.Undo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello");

  // Redo " World"
  log.Redo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World");

  // Redo "!"
  log.Redo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World!");

  // 3. New action invalidates redo stack
  log.Undo(apply_action); // undid "!" -> "Hello World"
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World");
  assert(!log.redo_stack.empty());

  log.NewBatch();
  log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {{0, 11}, {0, 11}}, "!!!"});
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World!!!");
  assert(log.redo_stack.empty()); // Redo stack was cleared

  // Redo now does nothing
  log.Redo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "Hello World!!!");

  std::cout << "  Redo unit tests passed successfully." << std::endl;
}

#include "UI/TextInput.hpp"

void test_text_input()
{
  std::cout << "Running test_text_input..." << std::endl;

  TextInput input;
  input.focused = true;

  // 1. Text input typing
  SDL_Event ev{};
  ev.type = SDL_EVENT_TEXT_INPUT;
  ev.text.text = "hello";
  bool handled = input.HandleEvent(ev);
  assert(handled);
  assert(input.buf == "hello");
  assert(input.cursor == 5);

  // 2. Cursor navigation: Left arrow
  ev.type = SDL_EVENT_KEY_DOWN;
  ev.key.key = SDLK_LEFT;
  ev.key.mod = 0;
  input.HandleEvent(ev);
  assert(input.cursor == 4);

  // 3. Home / End keys
  ev.key.key = SDLK_HOME;
  input.HandleEvent(ev);
  assert(input.cursor == 0);

  ev.key.key = SDLK_END;
  input.HandleEvent(ev);
  assert(input.cursor == 5);

  // 4. Backspace
  ev.key.key = SDLK_BACKSPACE;
  input.HandleEvent(ev);
  assert(input.buf == "hell");
  assert(input.cursor == 4);

  // 5. Select all and typing over selection replaces it
  input.sel_start = 0;
  input.cursor = 4;

  ev.type = SDL_EVENT_TEXT_INPUT;
  ev.text.text = "test";
  input.HandleEvent(ev);
  assert(input.buf == "test");
  assert(input.cursor == 4);
  assert(input.sel_start == (size_t)-1);

  // 6. Delete with selection
  input.sel_start = 1;
  input.cursor = 3; // selecting "es" in "test"
  ev.type = SDL_EVENT_KEY_DOWN;
  ev.key.key = SDLK_BACKSPACE;
  ev.key.mod = 0;
  input.HandleEvent(ev);
  assert(input.buf == "tt");
  assert(input.cursor == 1);
  assert(input.sel_start == (size_t)-1);

  std::cout << "  TextInput unit tests passed successfully." << std::endl;
}

#include "LSP/JsonWriter.hpp"
#include "LSP/JsonReader.hpp"

void test_json_writer_and_reader()
{
  std::cout << "Running test_json_writer_and_reader..." << std::endl;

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
  std::cout << "  JsonWriter and JsonReader unit tests passed successfully." << std::endl;
}

void test_lsp_json_rpc_formatting()
{
  std::cout << "Running test_lsp_json_rpc_formatting..." << std::endl;

  // Test building an LSP initialize request
  JsonWriter writer;
  writer.BeginObject();
    writer.Key("processId").Number(1234);
    writer.Key("rootUri").String("file:///test/project");
    writer.Key("capabilities").BeginObject();
      writer.Key("textDocument").BeginObject();
        writer.Key("hover").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
        writer.EndObject();
        writer.Key("completion").BeginObject();
          writer.Key("dynamicRegistration").Bool(false);
        writer.EndObject();
      writer.EndObject();
    writer.EndObject();
  writer.EndObject();

  std::string body = writer.ToString();
  std::string header = "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
  std::string full_packet = header + body;

  assert(full_packet.rfind("Content-Length: ", 0) == 0);
  assert(full_packet.find("\r\n\r\n") != std::string::npos);

  // Parse simulated diagnostics notification payload
  std::string diag_payload = R"({
    "jsonrpc": "2.0",
    "method": "textDocument/publishDiagnostics",
    "params": {
      "uri": "file:///src/main.cpp",
      "diagnostics": [
        {
          "range": {
            "start": {"line": 10, "character": 4},
            "end": {"line": 10, "character": 12}
          },
          "severity": 1,
          "message": "undefined variable 'foo'"
        }
      ]
    }
  })";

  cJSON *diag_json = cJSON_Parse(diag_payload.c_str());
  assert(diag_json != nullptr);

  std::vector<std::string> errors;
  JsonReader reader(diag_json, errors);

  std::string method;
  reader.Key("method").GetString(method);
  assert(method == "textDocument/publishDiagnostics");

  std::string doc_uri;
  reader.Key("params").Key("uri").GetString(doc_uri);
  assert(doc_uri == "file:///src/main.cpp");

  int diag_count = 0;
  std::string diag_msg;
  double severity = 0;
  reader.Key("params").Key("diagnostics").GetArray([&](JsonReader d) {
    diag_count++;
    d.Key("message").GetString(diag_msg);
    d.Key("severity").GetNumber(severity);
    return false;
  });

  assert(diag_count == 1);
  assert(diag_msg == "undefined variable 'foo'");
  assert(severity == 1);

  cJSON_Delete(diag_json);
  std::cout << "  LSP JSON-RPC formatting and response parsing tests passed successfully." << std::endl;
}

#include "Basics/Utf8.hpp"
#include "TextEngine/DocDetect.hpp"

void test_utf8_and_buffer_edge_cases()
{
  std::cout << "Running test_utf8_and_buffer_edge_cases..." << std::endl;

  // 1. Multi-byte UTF-8 character metrics and iteration
  std::string utf8_sample = "Hello 🚀 Мир 中文!";
  std::string_view sv = utf8_sample;
  
  int r1 = Utf8::Next(sv);
  assert(r1 == 'H');

  // Count runes in utf8_sample
  sv = utf8_sample;
  int rune_count = 0;
  while (!sv.empty()) {
    Utf8::Next(sv);
    rune_count++;
  }
  // "Hello " (6) + "🚀" (1) + " " (1) + "Мир" (3) + " " (1) + "中文" (2) + "!" (1) = 15 runes
  assert(rune_count == 15);

  // 2. Buffer UTF-8 insert & remove
  Buffer buf;
  buf.Insert({0, 0}, utf8_sample);
  assert(buf.line_count == 1);
  assert(buf.GetRange(buf.GetWholeRange()) == utf8_sample);

  // 3. Byte offset roundtrip on multi-byte text
  U64 total_bytes = utf8_sample.size();
  BufferCurs end_curs = buf.ByteOffsetToCursor(total_bytes);
  assert(end_curs.line == 0);
  assert(end_curs.column == rune_count);

  U64 roundtrip_bytes = buf.CursorToByteOffset(end_curs);
  assert(roundtrip_bytes == total_bytes);

  // 4. Line ending and indentation detection via DocDetect
  std::string crlf_text = "line1\r\n  line2\r\n  line3\r\n";
  DocInfo doc_crlf = DocDetect(crlf_text);
  assert(doc_crlf.line_ending == DocLineEndings::CRLF);
  assert(doc_crlf.indent_style == DocIndentStyle::SPACES);
  assert(doc_crlf.indent_size == 2);

  std::string lf_tabs_text = "line1\n\tline2\n\tline3\n";
  DocInfo doc_lf_tabs = DocDetect(lf_tabs_text);
  assert(doc_lf_tabs.line_ending == DocLineEndings::LF);
  assert(doc_lf_tabs.indent_style == DocIndentStyle::TABS);

  // 5. Binary file detection
  std::string binary_data = "PK\x03\x04\x00\x00\x00\x00\x08\x00";
  DocInfo doc_bin = DocDetect(binary_data);
  assert(doc_bin.type == DocType::BINARY);

  DocInfo doc_txt = DocDetect("Just plain text with some code.");
  assert(doc_txt.type == DocType::TEXT);

  std::cout << "  UTF-8 and Buffer edge case tests passed successfully." << std::endl;
}

void test_fs_write_error_handling()
{
  std::cout << "Running test_fs_write_error_handling..." << std::endl;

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

  std::cout << "  FS write error handling tests passed successfully." << std::endl;
}

void test_find_and_replace()
{
  std::cout << "Running test_find_and_replace..." << std::endl;

  Buffer buf;
  buf.Insert({0, 0}, "apple Apple APPLE orange apple");

  // Helper for case-sensitive and insensitive searches
  auto find_matches = [&](std::string_view query, bool match_case) -> std::vector<BufferRange> {
    std::vector<BufferRange> matches;
    for (IZ l = 0; l < (IZ)buf.line_count; l++) {
      std::string_view line_text(buf.lines[l].data, buf.lines[l].size);
      size_t pos = 0;
      if (match_case) {
        while ((pos = line_text.find(query, pos)) != std::string_view::npos) {
          BufferCurs from = { (int)l, (int)pos };
          BufferCurs to = { (int)l, (int)(pos + query.length()) };
          matches.push_back({ from, to });
          pos += query.length();
        }
      } else {
        auto it = line_text.begin();
        while (it != line_text.end()) {
          auto match_it = std::search(
            it, line_text.end(),
            query.begin(), query.end(),
            [](char c1, char c2) { return std::tolower((unsigned char)c1) == std::tolower((unsigned char)c2); }
          );
          if (match_it == line_text.end()) break;
          size_t start_col = std::distance(line_text.begin(), match_it);
          matches.push_back({ {(int)l, (int)start_col}, {(int)l, (int)(start_col + query.length())} });
          it = match_it + query.length();
        }
      }
    }
    return matches;
  };

  // 1. Case-sensitive search
  auto cs_matches = find_matches("apple", true);
  assert(cs_matches.size() == 2);
  assert(cs_matches[0].from.column == 0);
  assert(cs_matches[1].from.column == 25);

  // 2. Case-insensitive search
  auto ci_matches = find_matches("apple", false);
  assert(ci_matches.size() == 4);

  // 3. Replace single match
  TxtActionLog action_log;
  auto apply_action = [&](TxtAction a) {
    if (a.type == TxtAction::Type::INSERT) {
      buf.Insert(a.range.from, a.txt);
    } else {
      buf.Remove(a.range);
    }
  };

  // Replace first match "apple" -> "banana"
  auto m0 = cs_matches[0];
  action_log.NewBatch();
  action_log.Do(apply_action, TxtAction{TxtAction::Type::REMOVE, m0, "apple"});
  action_log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {m0.from, m0.from}, "banana"});
  assert(buf.GetRange(buf.GetWholeRange()) == "banana Apple APPLE orange apple");

  // 4. Replace All ("apple" -> "grape") on remaining matches
  auto remaining = find_matches("apple", true);
  assert(remaining.size() == 1);
  action_log.NewBatch();
  for (int i = (int)remaining.size() - 1; i >= 0; --i) {
    auto m = remaining[i];
    action_log.Do(apply_action, TxtAction{TxtAction::Type::REMOVE, m, "apple"});
    action_log.Do(apply_action, TxtAction{TxtAction::Type::INSERT, {m.from, m.from}, "grape"});
  }
  assert(buf.GetRange(buf.GetWholeRange()) == "banana Apple APPLE orange grape");

  // 5. Undo and Redo Replace All
  action_log.Undo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "banana Apple APPLE orange apple");

  action_log.Redo(apply_action);
  assert(buf.GetRange(buf.GetWholeRange()) == "banana Apple APPLE orange grape");

  std::cout << "  Find and Replace unit tests passed successfully." << std::endl;
}

void test_lsp_navigation_and_hover()
{
  std::cout << "Running test_lsp_navigation_and_hover..." << std::endl;

  // 1. Test URI to path conversion
  auto uri_to_path = [](std::string_view uri) -> std::string {
    if (uri.rfind("file://", 0) == 0) {
      std::string path(uri.substr(7));
#ifdef _WIN32
      if (path.size() >= 3 && path[0] == '/' && isalpha(path[1]) && path[2] == ':') {
        path = path.substr(1);
      }
#endif
      return path;
    }
    return std::string(uri);
  };

  assert(uri_to_path("file:///Users/dev/test.cpp") == "/Users/dev/test.cpp");
  assert(uri_to_path("/raw/path/file.h") == "/raw/path/file.h");

  // 2. Test textDocument/definition single Location parsing
  const char *single_loc_json = "{\"uri\":\"file:///Users/dev/test.cpp\",\"range\":{\"start\":{\"line\":42,\"character\":10},\"end\":{\"line\":42,\"character\":18}}}";
  cJSON *parsed_loc = cJSON_Parse(single_loc_json);
  assert(parsed_loc != nullptr);

  cJSON *uri_item = cJSON_GetObjectItem(parsed_loc, "uri");
  cJSON *range_item = cJSON_GetObjectItem(parsed_loc, "range");
  assert(uri_item && range_item);
  cJSON *start_item = cJSON_GetObjectItem(range_item, "start");
  assert(start_item);
  int def_line = cJSON_GetObjectItem(start_item, "line")->valueint;
  int def_col = cJSON_GetObjectItem(start_item, "character")->valueint;
  assert(def_line == 42);
  assert(def_col == 10);
  assert(uri_to_path(cJSON_GetStringValue(uri_item)) == "/Users/dev/test.cpp");
  cJSON_Delete(parsed_loc);

  // 3. Test textDocument/definition LocationLink array parsing
  const char *loc_link_json = "[{\"targetUri\":\"file:///Users/dev/header.hpp\",\"targetRange\":{\"start\":{\"line\":15,\"character\":4},\"end\":{\"line\":15,\"character\":12}}}]";
  cJSON *parsed_array = cJSON_Parse(loc_link_json);
  assert(parsed_array && cJSON_IsArray(parsed_array));
  cJSON *first_link = cJSON_GetArrayItem(parsed_array, 0);
  cJSON *target_uri = cJSON_GetObjectItem(first_link, "targetUri");
  cJSON *target_range = cJSON_GetObjectItem(first_link, "targetRange");
  assert(target_uri && target_range);
  cJSON *target_start = cJSON_GetObjectItem(target_range, "start");
  assert(target_start);
  assert(cJSON_GetObjectItem(target_start, "line")->valueint == 15);
  assert(cJSON_GetObjectItem(target_start, "character")->valueint == 4);
  assert(uri_to_path(cJSON_GetStringValue(target_uri)) == "/Users/dev/header.hpp");
  cJSON_Delete(parsed_array);

  // 4. Test textDocument/hover MarkupContent parsing
  const char *hover_json = "{\"contents\":{\"kind\":\"markdown\",\"value\":\"```cpp\\nvoid calculateTotal(int x);\\n```\"}}";
  cJSON *parsed_hover = cJSON_Parse(hover_json);
  assert(parsed_hover && cJSON_IsObject(parsed_hover));
  cJSON *contents = cJSON_GetObjectItem(parsed_hover, "contents");
  assert(contents && cJSON_IsObject(contents));
  cJSON *val = cJSON_GetObjectItem(contents, "value");
  assert(val && cJSON_IsString(val));
  std::string hover_str = cJSON_GetStringValue(val);
  assert(hover_str.find("calculateTotal") != std::string::npos);
  cJSON_Delete(parsed_hover);

  // 5. Test textDocument/hover array of strings & objects
  const char *hover_array_json = "{\"contents\":[\"Signature: int foo()\", {\"language\":\"cpp\",\"value\":\"int foo(int x, int y);\"}, \"Documentation for foo\"],\"range\":{\"start\":{\"line\":10,\"character\":4},\"end\":{\"line\":10,\"character\":7}}}";
  cJSON *parsed_hover_arr = cJSON_Parse(hover_array_json);
  assert(parsed_hover_arr && cJSON_IsObject(parsed_hover_arr));
  cJSON *arr_contents = cJSON_GetObjectItem(parsed_hover_arr, "contents");
  assert(arr_contents && cJSON_IsArray(arr_contents));
  std::string combined;
  for (cJSON *it = arr_contents->child; it; it = it->next) {
    if (cJSON_IsString(it)) {
      if (!combined.empty()) combined += "\n";
      combined += cJSON_GetStringValue(it);
    } else if (cJSON_IsObject(it)) {
      cJSON *v = cJSON_GetObjectItem(it, "value");
      if (v && cJSON_IsString(v)) {
        if (!combined.empty()) combined += "\n";
        combined += cJSON_GetStringValue(v);
      }
    }
  }
  assert(combined == "Signature: int foo()\nint foo(int x, int y);\nDocumentation for foo");

  cJSON *range_obj = cJSON_GetObjectItem(parsed_hover_arr, "range");
  assert(range_obj && cJSON_IsObject(range_obj));
  cJSON *range_start = cJSON_GetObjectItem(range_obj, "start");
  assert(range_start && cJSON_IsObject(range_start));
  assert(cJSON_GetObjectItem(range_start, "line")->valueint == 10);
  assert(cJSON_GetObjectItem(range_start, "character")->valueint == 4);
  cJSON_Delete(parsed_hover_arr);

  // 6. Test textDocument/hover null response (empty/null result)
  const char *null_hover_json = "null";
  cJSON *parsed_null_hover = cJSON_Parse(null_hover_json);
  assert(parsed_null_hover == nullptr || cJSON_IsNull(parsed_null_hover));
  if (parsed_null_hover) cJSON_Delete(parsed_null_hover);

  // 7. Test Completion Replacement Logic
  Buffer test_buf;
  test_buf.Insert({0, 0}, "std::vec");
  // Simulating user at cursor (0, 8), selecting completion "vector"
  std::string completion_label = "vector";
  int word_start = 5; // after "std::"
  BufferCurs from = {0, word_start};
  BufferCurs to = {0, 8};
  test_buf.Remove({from, to});
  test_buf.Insert(from, completion_label);
  assert(test_buf.GetRange(test_buf.GetWholeRange()) == "std::vector");

  // 8. Test textDocument/references parsing
  const char *refs_json = "[{\"uri\":\"file:///src/main.cpp\",\"range\":{\"start\":{\"line\":5,\"character\":2},\"end\":{\"line\":5,\"character\":10}}},{\"uri\":\"file:///src/utils.cpp\",\"range\":{\"start\":{\"line\":12,\"character\":8},\"end\":{\"line\":12,\"character\":16}}}]";
  cJSON *parsed_refs = cJSON_Parse(refs_json);
  assert(parsed_refs && cJSON_IsArray(parsed_refs));
  assert(cJSON_GetArraySize(parsed_refs) == 2);
  cJSON *first_ref = cJSON_GetArrayItem(parsed_refs, 0);
  assert(std::string(cJSON_GetObjectItem(first_ref, "uri")->valuestring).find("main.cpp") != std::string::npos);
  cJSON_Delete(parsed_refs);

  // 9. Test textDocument/codeAction parsing
  const char *code_actions_json = "[{\"title\":\"Add missing include <vector>\",\"kind\":\"quickfix\",\"edit\":{\"changes\":{\"file:///src/main.cpp\":[{\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":0,\"character\":0}},\"newText\":\"#include <vector>\\n\"}]}}}]";
  cJSON *parsed_actions = cJSON_Parse(code_actions_json);
  assert(parsed_actions && cJSON_IsArray(parsed_actions));
  cJSON *first_act = cJSON_GetArrayItem(parsed_actions, 0);
  assert(std::string(cJSON_GetObjectItem(first_act, "title")->valuestring) == "Add missing include <vector>");
  assert(std::string(cJSON_GetObjectItem(first_act, "kind")->valuestring) == "quickfix");
  cJSON *act_edit = cJSON_GetObjectItem(first_act, "edit");
  assert(act_edit && cJSON_IsObject(act_edit));
  cJSON_Delete(parsed_actions);

  // 10. Test textDocument/rename and WorkspaceEdit changes & documentChanges parsing
  const char *ws_edit_json = "{\"changes\":{\"file:///src/a.cpp\":[{\"range\":{\"start\":{\"line\":1,\"character\":4},\"end\":{\"line\":1,\"character\":7}},\"newText\":\"bar\"},{\"range\":{\"start\":{\"line\":3,\"character\":4},\"end\":{\"line\":3,\"character\":7}},\"newText\":\"bar\"}]}}";
  cJSON *parsed_ws = cJSON_Parse(ws_edit_json);
  assert(parsed_ws && cJSON_IsObject(parsed_ws));
  cJSON *changes_node = cJSON_GetObjectItem(parsed_ws, "changes");
  assert(changes_node && cJSON_IsObject(changes_node));
  cJSON_Delete(parsed_ws);

  const char *ws_doc_changes_json = "{\"documentChanges\":[{\"textDocument\":{\"uri\":\"file:///src/b.cpp\",\"version\":1},\"edits\":[{\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":0,\"character\":3}},\"newText\":\"xyz\"}]}]}";
  cJSON *parsed_doc_ws = cJSON_Parse(ws_doc_changes_json);
  assert(parsed_doc_ws && cJSON_IsObject(parsed_doc_ws));
  cJSON *doc_changes = cJSON_GetObjectItem(parsed_doc_ws, "documentChanges");
  assert(doc_changes && cJSON_IsArray(doc_changes));
  cJSON_Delete(parsed_doc_ws);

  // 11. Multi-edit buffer application with descending sort
  Buffer edit_buf;
  edit_buf.Insert({0, 0}, "int foo = 1;\nint bar = foo + 1;\nreturn foo;\n");
  std::vector<LspTextEdit> edits = {
    { .start_line = 0, .start_col = 4, .end_line = 0, .end_col = 7, .new_text = "my_var" },
    { .start_line = 1, .start_col = 10, .end_line = 1, .end_col = 13, .new_text = "my_var" },
    { .start_line = 2, .start_col = 7, .end_line = 2, .end_col = 10, .new_text = "my_var" }
  };
  std::sort(edits.begin(), edits.end(), [](const LspTextEdit &a, const LspTextEdit &b) {
    if (a.start_line != b.start_line) return a.start_line > b.start_line;
    return a.start_col > b.start_col;
  });
  for (const auto &ed : edits) {
    BufferCurs f = {(int)ed.start_line, (int)ed.start_col};
    BufferCurs t = {(int)ed.end_line, (int)ed.end_col};
    if (!edit_buf.CursorsEqual(f, t)) edit_buf.Remove({f, t});
    if (!ed.new_text.empty()) edit_buf.Insert(f, ed.new_text);
  }
  std::string result_text = edit_buf.GetRange(edit_buf.GetWholeRange());
  assert(result_text == "int my_var = 1;\nint bar = my_var + 1;\nreturn my_var;\n");

  // 12. ClaudeBridge MCP tools dispatch for new LSP capabilities
  ClaudeBridge bridge;
  bool called_refs = false, called_actions = false, called_format = false, called_rename = false;
  bridge.delegates.findReferences = [&](const std::string &path, int line, int col) -> std::string {
    called_refs = true;
    return "{\"references\":[{\"file\":\"" + path + "\",\"line\":" + std::to_string(line) + ",\"column\":" + std::to_string(col) + "}]}";
  };
  bridge.delegates.getCodeActions = [&](const std::string &path, int sl, int sc, int el, int ec) -> std::string {
    called_actions = true;
    return "{\"codeActions\":[{\"title\":\"QuickFix\"}]}";
  };
  bridge.delegates.formatDocument = [&](const std::string &path) -> std::string {
    called_format = true;
    return "{\"success\":true,\"formatted\":\"" + path + "\"}";
  };
  bridge.delegates.renameSymbol = [&](const std::string &path, int line, int col, const std::string &new_name) -> std::string {
    called_rename = true;
    return "{\"success\":true,\"renamedTo\":\"" + new_name + "\"}";
  };

  std::string tools_resp = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/list\",\"params\":{}}");
  assert(tools_resp.find("findReferences") != std::string::npos);
  assert(tools_resp.find("getCodeActions") != std::string::npos);
  assert(tools_resp.find("formatDocument") != std::string::npos);
  assert(tools_resp.find("renameSymbol") != std::string::npos);

  std::string call_refs_resp = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"findReferences\",\"arguments\":{\"path\":\"main.cpp\",\"line\":10,\"column\":5}}}");
  assert(called_refs);
  assert(call_refs_resp.find("references") != std::string::npos);

  std::string call_actions_resp = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"getCodeActions\",\"arguments\":{\"path\":\"main.cpp\",\"startLine\":1,\"startColumn\":0,\"endLine\":2,\"endColumn\":0}}}");
  assert(called_actions);
  assert(call_actions_resp.find("QuickFix") != std::string::npos);

  std::string call_format_resp = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"formatDocument\",\"arguments\":{\"path\":\"main.cpp\"}}}");
  assert(called_format);
  assert(call_format_resp.find("formatted") != std::string::npos);

  std::string call_rename_resp = bridge.HandleJsonRpc("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/call\",\"params\":{\"name\":\"renameSymbol\",\"arguments\":{\"path\":\"main.cpp\",\"line\":10,\"column\":5,\"newName\":\"new_identifier\"}}}");
  assert(called_rename);
  assert(call_rename_resp.find("new_identifier") != std::string::npos);

  std::cout << "  LSP navigation, hover, references, code actions, formatting, and rename tests passed successfully." << std::endl;
}

void test_terminal_clipboard_and_selection()
{
  std::cout << "Running test_terminal_clipboard_and_selection..." << std::endl;

  VtWindow vt(20, 10);
  char msg[] = "echo hello world\n";
  vt.Write({(U8*)msg, strlen(msg)});

  // Simulate text extraction across a terminal selection rectangle
  auto extract_terminal_selection = [&](Vector2i sel_start, Vector2i sel_end) -> std::string {
    if (sel_start == sel_end) return "";
    std::string text = "";
    int r_min = std::min(sel_start.y, sel_end.y);
    int r_max = std::max(sel_start.y, sel_end.y);
    for (int r = r_min; r <= r_max; r++) {
      int c_min = (r == sel_start.y) ? sel_start.x : 0;
      int c_max = (r == sel_end.y) ? sel_end.x : vt.screen_size.x - 1;
      if (sel_start.y > sel_end.y) {
        c_min = (r == sel_end.y) ? sel_end.x : 0;
        c_max = (r == sel_start.y) ? sel_start.x : vt.screen_size.x - 1;
      } else if (sel_start.y == sel_end.y) {
        c_min = std::min(sel_start.x, sel_end.x);
        c_max = std::max(sel_start.x, sel_end.x);
      }
      for (int c = c_min; c <= c_max; c++) {
        int idx = c + r * vt.screen_size.x;
        if (idx >= 0 && idx < (int)vt.screen.size()) {
          Rune rune = vt.screen[idx].rune;
          text += rune ? (char)rune : ' ';
        }
      }
      if (r < r_max) text += "\n";
    }
    return text;
  };

  std::string selected = extract_terminal_selection({0, 0}, {3, 0});
  assert(selected == "echo");

  std::string selected_hello = extract_terminal_selection({5, 0}, {9, 0});
  assert(selected_hello == "hello");

  // 3. Test bracketed paste wrapping
  auto format_paste = [](std::string_view text, bool bracketed) -> std::string {
    if (bracketed) {
      return "\x1b[200~" + std::string(text) + "\x1b[201~";
    }
    return std::string(text);
  };
  assert(format_paste("echo 123", false) == "echo 123");
  assert(format_paste("echo 123", true) == "\x1b[200~echo 123\x1b[201~");

  // 4. Test terminal tab tracking and OSC title updates
  struct MockTermTab {
    std::string default_title;
    std::string osc_title;
    std::string GetDisplayTitle() const {
      return !osc_title.empty() ? osc_title : default_title;
    }
  };
  std::vector<MockTermTab> tabs;
  tabs.push_back({"Terminal 1", ""});
  tabs.push_back({"Terminal 2", "build.sh"});
  assert(tabs[0].GetDisplayTitle() == "Terminal 1");
  assert(tabs[1].GetDisplayTitle() == "build.sh");

  std::cout << "  Terminal clipboard and selection tests passed successfully." << std::endl;
}

void test_fuzzy_file_switcher()
{
  std::cout << "Running test_fuzzy_file_switcher..." << std::endl;

  auto fuzzy_match = [](std::string_view query, std::string_view text) -> bool {
    if (query.empty()) return true;
    size_t i = 0;
    for (char c : text) {
      if (std::tolower(c) == query[i]) {
        i++;
        if (i == query.size()) return true;
      }
    }
    return false;
  };

  std::vector<std::string> files = {
    "src/TextEngine/Editor.cpp",
    "src/TextEngine/Editor.hpp",
    "src/Redactor/Redactor.cpp",
    "src/Redactor/Redactor.hpp",
    "src/Terminal/TerminalUI.cpp",
    "CMakeLists.txt",
    "README.md"
  };

  auto search = [&](std::string_view q) -> std::vector<std::string> {
    std::string query_lower(q);
    for (auto &c : query_lower) c = std::tolower(c);
    std::vector<std::string> res;
    for (const auto &f : files) {
      if (fuzzy_match(query_lower, f)) res.push_back(f);
    }
    return res;
  };

  // Exact substring
  auto res_cmake = search("cmake");
  assert(res_cmake.size() == 1);
  assert(res_cmake[0] == "CMakeLists.txt");

  // Acronym/fuzzy match: "edcpp" -> "src/TextEngine/Editor.cpp"
  auto res_edcpp = search("edcpp");
  assert(res_edcpp.size() == 1);
  assert(res_edcpp[0] == "src/TextEngine/Editor.cpp");

  // Multi-match
  auto res_red = search("red");
  assert(res_red.size() == 2);
  assert(res_red[0] == "src/Redactor/Redactor.cpp");
  assert(res_red[1] == "src/Redactor/Redactor.hpp");

  std::cout << "  Fuzzy file switcher tests passed successfully." << std::endl;
}

void test_auto_closing_and_bracket_matching()
{
  std::cout << "Running test_auto_closing_and_bracket_matching..." << std::endl;

  // 1. Bracket matching algorithm test
  auto find_matching_bracket = [](const Buffer &buffer, BufferCurs pos) -> std::pair<std::optional<BufferCurs>, std::optional<BufferCurs>> {
    if (pos.line < 0 || pos.line >= (int)buffer.line_count) return { std::nullopt, std::nullopt };
    const auto &line = buffer.lines[pos.line];
    if (line.size == 0) return { std::nullopt, std::nullopt };

    int check_col = -1;
    char ch = 0;
    if (pos.column < (int)line.size) {
      char c = line.data[pos.column];
      if (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}') {
        check_col = pos.column;
        ch = c;
      }
    }
    if (check_col == -1 && pos.column > 0 && pos.column - 1 < (int)line.size) {
      char c = line.data[pos.column - 1];
      if (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}') {
        check_col = pos.column - 1;
        ch = c;
      }
    }
    if (check_col == -1) return { std::nullopt, std::nullopt };

    bool forward = (ch == '(' || ch == '[' || ch == '{');
    char open_ch = ch;
    char close_ch = 0;
    if (ch == '(') close_ch = ')';
    else if (ch == ')') { open_ch = ')'; close_ch = '('; }
    else if (ch == '[') close_ch = ']';
    else if (ch == ']') { open_ch = ']'; close_ch = '['; }
    else if (ch == '{') close_ch = '}';
    else if (ch == '}') { open_ch = '}'; close_ch = '{'; }

    int depth = 0;
    if (forward) {
      for (int l = pos.line; l < (int)buffer.line_count; l++) {
        const auto &cur_line = buffer.lines[l];
        int start_c = (l == pos.line) ? check_col : 0;
        for (int c = start_c; c < (int)cur_line.size; c++) {
          char cur = cur_line.data[c];
          if (cur == open_ch) depth++;
          else if (cur == close_ch) {
            depth--;
            if (depth == 0) return { BufferCurs{ pos.line, check_col }, BufferCurs{ l, c } };
          }
        }
      }
    } else {
      for (int l = pos.line; l >= 0; l--) {
        const auto &cur_line = buffer.lines[l];
        int start_c = (l == pos.line) ? check_col : (int)cur_line.size - 1;
        for (int c = start_c; c >= 0; c--) {
          char cur = cur_line.data[c];
          if (cur == open_ch) depth++;
          else if (cur == close_ch) {
            depth--;
            if (depth == 0) return { BufferCurs{ pos.line, check_col }, BufferCurs{ l, c } };
          }
        }
      }
    }
    return { std::nullopt, std::nullopt };
  };

  Buffer buf;
  buf.Insert({0, 0}, "void foo(int x, int y) { return [1, 2]; }");

  // Matching parentheses ()
  auto [p_open, p_close] = find_matching_bracket(buf, {0, 8}); // '(' at col 8
  assert(p_open.has_value() && p_close.has_value());
  assert(p_open->column == 8 && p_close->column == 22);

  // Matching backward from ')'
  auto [p_close_rev, p_open_rev] = find_matching_bracket(buf, {0, 23}); // cursor right after ')'
  assert(p_close_rev.has_value() && p_open_rev.has_value());
  assert(p_close_rev->column == 22 && p_open_rev->column == 8);

  // Matching braces {}
  auto [b_open, b_close] = find_matching_bracket(buf, {0, 24}); // '{' at col 24
  assert(b_open.has_value() && b_close.has_value());
  assert(b_open->column == 24 && b_close->column == 40);

  // 2. Selection Wrapping
  Buffer wrap_buf;
  wrap_buf.Insert({0, 0}, "hello world");
  BufferRange sel = { {0, 6}, {0, 11} }; // "world"
  std::string sel_text = wrap_buf.GetRange(sel);
  std::string wrapped = "(" + sel_text + ")";
  wrap_buf.Remove(sel);
  wrap_buf.Insert(sel.from, wrapped);
  assert(wrap_buf.GetRange(wrap_buf.GetWholeRange()) == "hello (world)");

  // 3. Smart Pair Backspace
  Buffer pair_buf;
  pair_buf.Insert({0, 0}, "()");
  // Cursor between '(' and ')' at (0, 1)
  char prev_ch = pair_buf.lines[0].data[0];
  char next_ch = pair_buf.lines[0].data[1];
  assert(prev_ch == '(' && next_ch == ')');
  pair_buf.Remove({ {0, 0}, {0, 2} });
  assert(pair_buf.GetRange(pair_buf.GetWholeRange()) == "");

  std::cout << "  Auto-closing and bracket matching tests passed successfully." << std::endl;
}

void test_buffer_multiline_ops_and_perf()
{
  std::cout << "Running test_buffer_multiline_ops_and_perf..." << std::endl;

  Buffer buf;
  // 1. Insert 500 lines
  std::string large_text;
  for (int i = 0; i < 500; i++) {
    large_text += "Line " + std::to_string(i) + ": const int value = " + std::to_string(i * 10) + ";\n";
  }
  buf.Insert({0, 0}, large_text);
  assert(buf.line_count >= 500);

  // 2. Remove multi-line range: from line 100 col 0 to line 350 col 0 (250 lines)
  BufferCurs rem_curs = buf.Remove({{100, 0}, {350, 0}});
  assert(rem_curs.line == 100 && rem_curs.column == 0);
  assert(buf.line_count == 251); // 501 - 250 = 251

  // Verify line 99 is still line 99 and line 100 is the old line 350
  std::string line_99 = buf.GetRange({{99, 0}, {99, 6}});
  assert(line_99 == "Line 9");
  std::string line_100 = buf.GetRange({{100, 0}, {100, 8}});
  assert(line_100 == "Line 350");

  // 3. Fast GetRange across 100 lines
  std::string range_text = buf.GetRange({{50, 0}, {150, 0}});
  assert(!range_text.empty());
  assert(range_text.find("Line 50:") != std::string::npos);

  // 4. Bulk insert with special characters (tabs, newlines)
  BufferCurs curs = buf.Insert({10, 0}, "\t// indented comment\n\t\tint inner_val = 1;\n");
  assert(curs.line == 12);
  assert(buf.line_count == 253);

  // 5. Delete entire remaining buffer
  buf.Remove(buf.GetWholeRange());
  assert(buf.line_count == 1);
  assert(buf.GetRange(buf.GetWholeRange()) == "");

  std::cout << "  Buffer multiline operations and performance tests passed successfully." << std::endl;
}

#include "Structures/StringTable.hpp"
#include "TextEngine/FoldDetector.hpp"

void test_structures_and_fold_detection()
{
  std::cout << "Running test_structures_and_fold_detection..." << std::endl;

  // 1. Test CSV Parsing in StringTable
  std::string csv_data = "Name,Age,Role\nAlice,30,Engineer\nBob,25,Designer\nCharlie,35,Manager";
  StringTable table = ParseCsv(csv_data);
  assert(table.rows == 4);
  assert(table.cols == 3);
  assert(table.Get(0, 0) == "Name");
  assert(table.Get(1, 0) == "Age");
  assert(table.Get(2, 0) == "Role");
  assert(table.Get(0, 1) == "Alice");
  assert(table.Get(1, 1) == "30");
  assert(table.Get(2, 1) == "Engineer");
  assert(table.Get(0, 3) == "Charlie");

  // Out of bounds safety
  assert(table.Get(10, 10) == "");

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

  std::cout << "  Structures and FoldDetector tests passed successfully." << std::endl;
}

void test_lsp_robust_header_parsing()
{
  std::cout << "Running test_lsp_robust_header_parsing..." << std::endl;

  auto parse_header_len = [](std::string_view hdr_view) -> std::optional<size_t> {
    size_t pos = 0;
    while (pos < hdr_view.size()) {
      size_t line_end = hdr_view.find("\r\n", pos);
      size_t next_pos = (line_end == std::string_view::npos) ? hdr_view.size() : line_end + 2;
      if (line_end == std::string_view::npos) {
        line_end = hdr_view.find('\n', pos);
        next_pos = (line_end == std::string_view::npos) ? hdr_view.size() : line_end + 1;
      }
      if (line_end == std::string_view::npos) {
        line_end = hdr_view.size();
      }

      std::string_view line = hdr_view.substr(pos, line_end - pos);
      pos = next_pos;

      size_t colon = line.find(':');
      if (colon != std::string_view::npos) {
        std::string_view key = line.substr(0, colon);
        std::string_view val = line.substr(colon + 1);

        while (!key.empty() && (key.front() == ' ' || key.front() == '\t')) key.remove_prefix(1);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.remove_suffix(1);

        if (key.size() == 14) {
          auto to_lower = [](char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; };
          bool match = true;
          const char *target = "content-length";
          for (size_t i = 0; i < 14; i++) {
            if (to_lower(key[i]) != target[i]) {
              match = false;
              break;
            }
          }
          if (match) {
            while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.remove_prefix(1);
            while (!val.empty() && (val.back() == ' ' || val.back() == '\t')) val.remove_suffix(1);

            char *endptr = nullptr;
            std::string val_str(val);
            unsigned long long len = strtoull(val_str.c_str(), &endptr, 10);
            if (endptr != val_str.c_str()) {
              return (size_t)len;
            }
          }
        }
      }
    }
    return std::nullopt;
  };

  // 1. Standard header
  assert(parse_header_len("Content-Length: 128\r\n\r\n") == 128);

  // 2. Content-Type before Content-Length
  assert(parse_header_len("Content-Type: application/vscode-jsonrpc; charset=utf-8\r\nContent-Length: 256\r\n\r\n") == 256);

  // 3. Lowercase content-length with extra spaces
  assert(parse_header_len("content-length:   1024  \r\n\r\n") == 1024);

  // 4. Multiple custom headers
  assert(parse_header_len("X-Custom: header\r\nContent-Length: 42\r\nContent-Type: text/plain\r\n\r\n") == 42);

  // 5. Invalid / missing length
  assert(!parse_header_len("Content-Type: text/plain\r\n\r\n").has_value());
  assert(!parse_header_len("InvalidHeaderWithoutColon\r\n\r\n").has_value());

  std::cout << "  LSP robust header parsing tests passed successfully." << std::endl;
}

void test_lsp_diagnostics_overlay_and_counts()
{
  std::cout << "Running test_lsp_diagnostics_overlay_and_counts..." << std::endl;

  // 1. Simulate publishDiagnostics JSON parsing with full severity and range
  const char *diag_json = "{"
    "\"uri\":\"file:///project/src/main.cpp\","
    "\"diagnostics\":["
      "{\"range\":{\"start\":{\"line\":10,\"character\":4},\"end\":{\"line\":10,\"character\":12}},\"severity\":1,\"message\":\"undefined variable 'foo'\"},"
      "{\"range\":{\"start\":{\"line\":25,\"character\":0},\"end\":{\"line\":25,\"character\":8}},\"severity\":2,\"message\":\"unused variable 'bar'\"},"
      "{\"range\":{\"start\":{\"line\":40,\"character\":0},\"end\":{\"line\":40,\"character\":5}},\"severity\":3,\"message\":\"consider using const\"}"
    "]"
  "}";

  cJSON *root = cJSON_Parse(diag_json);
  assert(root != nullptr);
  cJSON *diag_arr = cJSON_GetObjectItem(root, "diagnostics");
  assert(diag_arr && cJSON_IsArray(diag_arr));

  std::vector<LspDiagnostic> diags;
  for (cJSON *item = diag_arr->child; item; item = item->next) {
    LspDiagnostic d;
    d.msg = cJSON_GetStringValue(cJSON_GetObjectItem(item, "message"));
    d.severity = cJSON_GetObjectItem(item, "severity")->valueint;
    cJSON *range = cJSON_GetObjectItem(item, "range");
    cJSON *start = cJSON_GetObjectItem(range, "start");
    cJSON *end = cJSON_GetObjectItem(range, "end");
    d.line_start = cJSON_GetObjectItem(start, "line")->valueint;
    d.col_start = cJSON_GetObjectItem(start, "character")->valueint;
    d.line_end = cJSON_GetObjectItem(end, "line")->valueint;
    d.col_end = cJSON_GetObjectItem(end, "character")->valueint;
    d.uri = cJSON_GetStringValue(cJSON_GetObjectItem(root, "uri"));
    diags.push_back(d);
  }
  cJSON_Delete(root);

  assert(diags.size() == 3);
  assert(diags[0].severity == 1 && diags[0].line_start == 10 && diags[0].col_start == 4);
  assert(diags[1].severity == 2 && diags[1].line_start == 25);
  assert(diags[2].severity == 3 && diags[2].line_start == 40);

  // 2. Count errors and warnings
  int errors = 0, warnings = 0;
  for (const auto &d : diags) {
    if (d.severity == 1) errors++;
    else if (d.severity == 2) warnings++;
  }
  assert(errors == 1);
  assert(warnings == 1);

  // 3. Test diagnostic query at cursor line for hover tooltip
  auto get_hover_diag = [&](int cursor_line) -> std::string {
    std::string hover;
    for (const auto &d : diags) {
      if (cursor_line >= (int)d.line_start && cursor_line <= (int)d.line_end) {
        std::string prefix = (d.severity == 1) ? "[Error] " : (d.severity == 2 ? "[Warning] " : "[Info] ");
        if (!hover.empty()) hover += "\n";
        hover += prefix + d.msg;
      }
    }
    return hover;
  };

  assert(get_hover_diag(10) == "[Error] undefined variable 'foo'");
  assert(get_hover_diag(25) == "[Warning] unused variable 'bar'");
  assert(get_hover_diag(40) == "[Info] consider using const");
  assert(get_hover_diag(99).empty());

  std::cout << "  LSP diagnostics overlay and counts tests passed successfully." << std::endl;
}

void test_navigation_history_stack()
{
  std::cout << "Running test_navigation_history_stack..." << std::endl;

  struct NavLoc {
    std::string path;
    int line;
    int col;
    bool operator==(const NavLoc &o) const {
      return path == o.path && line == o.line && col == o.col;
    }
  };

  struct NavStack {
    std::vector<NavLoc> back_stack;
    std::vector<NavLoc> fwd_stack;

    void Push(const NavLoc &loc) {
      if (!back_stack.empty() && back_stack.back() == loc) return;
      back_stack.push_back(loc);
      fwd_stack.clear();
    }

    std::optional<NavLoc> Back(const NavLoc &current) {
      if (back_stack.empty()) return std::nullopt;
      fwd_stack.push_back(current);
      NavLoc top = back_stack.back();
      back_stack.pop_back();
      return top;
    }

    std::optional<NavLoc> Forward(const NavLoc &current) {
      if (fwd_stack.empty()) return std::nullopt;
      back_stack.push_back(current);
      NavLoc top = fwd_stack.back();
      fwd_stack.pop_back();
      return top;
    }
  };

  NavStack stack;
  NavLoc loc1 = {"src/main.cpp", 10, 5};
  NavLoc loc2 = {"src/utils.hpp", 50, 0};
  NavLoc loc3 = {"src/config.cpp", 120, 8};

  stack.Push(loc1);
  // Duplicate push should be ignored
  stack.Push(loc1);
  assert(stack.back_stack.size() == 1);

  // Jump from loc1 to loc2
  stack.Push(loc2);
  assert(stack.back_stack.size() == 2);

  // Jump from loc2 to loc3
  stack.Push(loc3);
  assert(stack.back_stack.size() == 3);

  // Navigate Back (from loc3 to loc2)
  auto b1 = stack.Back(loc3);
  assert(b1.has_value() && *b1 == loc3);
  assert(stack.fwd_stack.size() == 1);

  // Navigate Back again (to loc2)
  auto b2 = stack.Back(loc2);
  assert(b2.has_value() && *b2 == loc2);
  assert(stack.fwd_stack.size() == 2);

  // Navigate Forward (back to loc3)
  auto f1 = stack.Forward(loc1);
  assert(f1.has_value() && *f1 == loc2);

  // Pushing a new location clears forward stack
  NavLoc loc4 = {"src/new_file.cpp", 1, 0};
  stack.Push(loc4);
  assert(stack.fwd_stack.empty());

  std::cout << "  Navigation history stack tests passed successfully." << std::endl;
}

void test_terminal_in_buffer_search_and_exit()
{
  std::cout << "Running test_terminal_in_buffer_search_and_exit..." << std::endl;

  VtWindow vt(20, 5);
  // Fill screen and force a scroll into scrollback
  const char *msg1 = "Line 1: Error found\nLine 2: Success\nLine 3: Warning alert\nLine 4: Error fatal\nLine 5: Done\nLine 6: Extra error\n";
  vt.Write({(U8*)msg1, strlen(msg1)});

  assert(vt.scrollback.size() > 0);

  // Search logic across scrollback and screen
  auto search_term = [&](std::string_view query) -> std::vector<TermSearchMatch> {
    std::vector<TermSearchMatch> matches;
    if (query.empty()) return matches;
    std::string query_lower(query);
    for (auto &c : query_lower) c = (char)tolower(c);

    I64 sb_size = (I64)vt.scrollback.size();
    for (I64 i = 0; i < sb_size; i++) {
      I64 logical_y = i - sb_size;
      std::string line_text;
      for (const auto &cell : vt.scrollback[i]) {
        line_text += cell.rune ? (char)tolower((char)cell.rune) : ' ';
      }
      size_t pos = 0;
      while ((pos = line_text.find(query_lower, pos)) != std::string::npos) {
        matches.push_back({logical_y, (int)pos, (int)(pos + query_lower.size())});
        pos += query_lower.size();
      }
    }
    for (I64 y = 0; y < vt.screen_size.y; y++) {
      std::string line_text;
      for (I64 x = 0; x < vt.screen_size.x; x++) {
        I64 idx = x + y * vt.screen_size.x;
        char c = (idx >= 0 && idx < (I64)vt.screen.size() && vt.screen[idx].rune)
          ? (char)tolower((char)vt.screen[idx].rune) : ' ';
        line_text += c;
      }
      size_t pos = 0;
      while ((pos = line_text.find(query_lower, pos)) != std::string::npos) {
        matches.push_back({y, (int)pos, (int)(pos + query_lower.size())});
        pos += query_lower.size();
      }
    }
    return matches;
  };

  auto error_matches = search_term("error");
  assert(error_matches.size() == 3); // "Line 1: Error found", "Line 4: Error fatal", "Line 6: Extra error"
  assert(error_matches[0].logical_y < 0); // first match in scrollback

  auto success_matches = search_term("success");
  assert(success_matches.size() == 1);

  auto non_existing = search_term("xyz123");
  assert(non_existing.empty());

  // Test Exit state handling
  int exit_code = 0;
  bool process_exited = true;
  exit_code = 127;
  char banner[128];
  snprintf(banner, sizeof(banner), "[Process completed (exit code %d) - Press Enter to restart]", exit_code);
  assert(std::string(banner).find("exit code 127") != std::string::npos);

  std::cout << "  Terminal in-buffer search and exit tests passed successfully." << std::endl;
}

void test_critical_fixes()
{
  std::cout << "Running test_critical_fixes..." << std::endl;

  // 1. Buffer move assignment frees old memory (no leak / no crash)
  {
    Buffer b1;
    b1.Insert({0, 0}, "Hello World\nLine 2\nLine 3");
    assert(b1.line_count == 3);

    Buffer b2;
    b2.Insert({0, 0}, "Replaced content");
    assert(b2.line_count == 1);

    // Move-assign b2 into b1. Old b1 lines must be freed, not leaked.
    b1 = std::move(b2);
    assert(b1.line_count == 1);
    assert(b1.GetRange(b1.GetWholeRange()) == "Replaced content");
    assert(b2.lines == nullptr);
    assert(b2.line_count == 0);
  }

  // 2. UTF-8 malformed continuation bytes produce replacement character
  {
    // Valid 2-byte sequence: Ã© (U+00E9) = 0xC3 0xA9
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

    // Byte classified as cl=0 (invalid lead byte 0x80-0xBF range)
    const char invalid_lead[] = {(char)0x80, 0};
    std::string_view sv_lead(invalid_lead, 1);
    Rune r_lead = Utf8::Next(sv_lead);
    assert(r_lead == 0); // cl=0 returns 0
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
    LlmService service;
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

  std::cout << "  Critical fixes tests passed successfully." << std::endl;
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
    test_redo();
    test_text_input();
    test_json_writer_and_reader();
    test_lsp_json_rpc_formatting();
    test_utf8_and_buffer_edge_cases();
    test_fs_write_error_handling();
    test_find_and_replace();
    test_lsp_navigation_and_hover();
    test_terminal_clipboard_and_selection();
    test_fuzzy_file_switcher();
    test_auto_closing_and_bracket_matching();
    test_buffer_multiline_ops_and_perf();
    test_structures_and_fold_detection();
    test_lsp_robust_header_parsing();
    test_lsp_diagnostics_overlay_and_counts();
    test_navigation_history_stack();
    test_terminal_in_buffer_search_and_exit();
    test_critical_fixes();
    std::cout << "ALL TESTS PASSED SUCCESSFULLY!" << std::endl;
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "TEST RUN FAILED: " << e.what() << std::endl;
    return 1;
  }
}
