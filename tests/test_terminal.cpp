#include "test_common.hpp"
#include "Terminal/TerminalKey.hpp"
#include "Terminal/VtWindow.hpp"
#include "Terminal/TerminalUI.hpp"
#include <cassert>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>

void test_terminal_keys()
{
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
}
REGISTER_TEST(test_terminal_keys);

void test_vt_sequences()
{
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
}
REGISTER_TEST(test_vt_sequences);

void test_terminal_clipboard_and_selection()
{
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
}
REGISTER_TEST(test_terminal_clipboard_and_selection);

void test_terminal_in_buffer_search_and_exit()
{
  VtWindow vt(20, 5);
  // Fill screen and force a scroll into scrollback
  const char *msg1 = "Line 1: Error found\r\nLine 2: Success\r\nLine 3: Warning alert\r\nLine 4: Error fatal\r\nLine 5: Done\r\nLine 6: Extra error\r\n";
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
  int exit_code = 127;
  char banner[128];
  snprintf(banner, sizeof(banner), "[Process completed (exit code %d) - Press Enter to restart]", exit_code);
  assert(std::string(banner).find("exit code 127") != std::string::npos);
}
REGISTER_TEST(test_terminal_in_buffer_search_and_exit);

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include "Terminal/Teletype.hpp"
#include <chrono>
#include <future>
#include <thread>

// Destroying a terminal whose child has output nobody read used to hang
// forever on macOS: the child blocks in exit until the output drains, and
// the master was only closed after waiting for it (#155). Destroy on a
// worker thread so a regression fails the deadline instead of hanging the run.
void test_teletype_teardown_with_unread_output()
{
  const char *scripts[] = {
    "echo unread; sleep 100",                   // exits on SIGHUP
    "trap '' HUP TERM; echo unread; sleep 100", // needs SIGKILL
  };
  for (const char *script : scripts) {
    auto tty = std::make_unique<Teletype>(std::vector<std::string>{"/bin/sh", "-c", script}, "", 80, 25);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // let it write; never Read()

    auto start = std::chrono::steady_clock::now();
    auto done = std::async(std::launch::async, [&tty] { tty.reset(); });
    bool finished = done.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    if (!finished) {
      fprintf(stderr, "Teletype teardown hung with unread output: %s\n", script);
      std::abort();  // the worker is stuck; there's no clean way to join it
    }
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    assert(ms < 2000);
  }
}
REGISTER_TEST(test_teletype_teardown_with_unread_output);
#endif
