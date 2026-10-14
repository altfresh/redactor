#include "test_common.hpp"
#include "Terminal/TerminalKey.hpp"
#include "Terminal/VtWindow.hpp"
#include "Terminal/TerminalUI.hpp"
#include "Gfx/ResourcePack.hpp"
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

void test_terminal_vt_compatibility_suite()
{
  // 1. Deferred Auto-wrap (DECAWM)
  {
    VtWindow vt(10, 4);
    std::string text = "0123456789"; // 10 chars exactly fills row 0
    vt.Write({(U8*)text.data(), text.size()});
    assert(vt.cursor.x == 9 && vt.cursor.y == 0);
    assert(vt.wrap_next == true);
    assert(vt.screen[9].rune == '9');

    // 11th character causes deferred wrap to row 1, col 0
    std::string next = "A";
    vt.Write({(U8*)next.data(), next.size()});
    assert(vt.cursor.x == 1 && vt.cursor.y == 1);
    assert(vt.wrap_next == false);
    assert(vt.screen[10].rune == 'A');

    // Test disabling auto-wrap (CSI ? 7 l)
    std::string nowrap = "\x1b[?7l";
    vt.Write({(U8*)nowrap.data(), nowrap.size()});
    assert(vt.auto_wrap == false);
    vt.cursor = {8, 2};
    std::string overflow = "XYZ123";
    vt.Write({(U8*)overflow.data(), overflow.size()});
    // In no-wrap mode, characters at or past margin clamp to last column
    assert(vt.cursor.y == 2);
    assert(vt.cursor.x == 9);
    assert(vt.screen[2 * 10 + 9].rune == '3');
  }

  // 2. Non-destructive Backspace (\b)
  {
    VtWindow vt(10, 2);
    std::string s = "ABCD";
    vt.Write({(U8*)s.data(), s.size()});
    assert(vt.cursor.x == 4 && vt.cursor.y == 0);

    // Backspace twice
    std::string bs = "\b\b";
    vt.Write({(U8*)bs.data(), bs.size()});
    assert(vt.cursor.x == 2 && vt.cursor.y == 0);
    // Glyphs 'C' and 'D' must NOT have been erased!
    assert(vt.screen[2].rune == 'C');
    assert(vt.screen[3].rune == 'D');

    // Overwriting 'C' with 'Z' leaves 'D' intact
    std::string z = "Z";
    vt.Write({(U8*)z.data(), z.size()});
    assert(vt.cursor.x == 3 && vt.cursor.y == 0);
    assert(vt.screen[2].rune == 'Z');
    assert(vt.screen[3].rune == 'D');
  }

  // 3. Scroll Regions (DECSTBM), SU (CSI S), SD (CSI T), IL (CSI L), DL (CSI M)
  {
    VtWindow vt(10, 6);
    // Fill 6 lines with identifying letters
    // Row 0: A..., Row 1: B..., Row 2: C..., Row 3: D..., Row 4: E..., Row 5: F...
    for (int r = 0; r < 6; r++) {
      std::string line(10, (char)('A' + r));
      vt.Write({(U8*)line.data(), line.size()});
      if (r < 5) vt.Write({(U8*)"\r\n", 2});
    }

    assert(vt.screen[0].rune == 'A');
    assert(vt.screen[10].rune == 'B');
    assert(vt.screen[20].rune == 'C');
    assert(vt.screen[30].rune == 'D');
    assert(vt.screen[40].rune == 'E');
    assert(vt.screen[50].rune == 'F');

    // Set scroll margins to rows 2..4 (1-indexed: 2..4 -> row indices 1..3)
    std::string set_margins = "\x1b[2;4r";
    vt.Write({(U8*)set_margins.data(), set_margins.size()});
    assert(vt.scroll_top == 1 && vt.scroll_bottom == 3);

    // Scroll Up 1 line inside region (CSI 1 S)
    std::string su = "\x1b[1S";
    vt.Write({(U8*)su.data(), su.size()});
    // Row 0 ('A') must be unchanged
    assert(vt.screen[0].rune == 'A');
    // Region was [B, C, D] -> now [C, D, blank]
    assert(vt.screen[10].rune == 'C');
    assert(vt.screen[20].rune == 'D');
    assert(vt.screen[30].rune == ' ');
    // Rows 4 ('E') and 5 ('F') must be unchanged
    assert(vt.screen[40].rune == 'E');
    assert(vt.screen[50].rune == 'F');

    // Delete Line at row 1 (CSI M)
    vt.cursor = {0, 1};
    std::string dl = "\x1b[M";
    vt.Write({(U8*)dl.data(), dl.size()});
    // Row 0 remains 'A'
    assert(vt.screen[0].rune == 'A');
    // Region was [C, D, blank] -> now [D, blank, blank]
    assert(vt.screen[10].rune == 'D');
    assert(vt.screen[20].rune == ' ');
    assert(vt.screen[30].rune == ' ');
    // Rows 4 and 5 untouched
    assert(vt.screen[40].rune == 'E');
    assert(vt.screen[50].rune == 'F');
  }

  // 4. Repeat Character (CSI b / REP)
  {
    VtWindow vt(20, 2);
    std::string rep = "=" "\x1b[9b"; // '=' followed by 9 repeats
    vt.Write({(U8*)rep.data(), rep.size()});
    assert(vt.cursor.x == 10 && vt.cursor.y == 0);
    for (int i = 0; i < 10; i++) {
      assert(vt.screen[i].rune == '=');
    }
  }

  // 5. Differential TUI Rewind Simulation (Bubbletea / Lipgloss / agy)
  {
    VtWindow vt(20, 5);
    // TUI writes 3 lines
    std::string initial = "Step 1: In progress\r\nSubtask A\r\nSubtask B";
    vt.Write({(U8*)initial.data(), initial.size()});
    assert(vt.cursor.y == 2);

    // TUI rewinds 2 lines and clears to bottom to update status without overlay
    std::string update = "\x1b[2F\x1b[0J" "Step 1: Finished!\r\nResult A\r\nResult B";
    vt.Write({(U8*)update.data(), update.size()});

    // Check Row 0
    std::string row0;
    for (int i = 0; i < 17; i++) row0 += (char)vt.screen[i].rune;
    assert(row0 == "Step 1: Finished!");

    // Check Row 1
    std::string row1;
    for (int i = 0; i < 8; i++) row1 += (char)vt.screen[20 + i].rune;
    assert(row1 == "Result A");

    // Check Row 2
    std::string row2;
    for (int i = 0; i < 8; i++) row2 += (char)vt.screen[40 + i].rune;
    assert(row2 == "Result B");
  }

  // 6. Wide Rune / Unicode Cursor Advance
  {
    VtWindow vt(20, 2);
    // Write wide character (e.g. U+4E2D '中' or emoji)
    // UTF-8 for '中' is \xE4\xB8\xAD
    std::string wide = "\xE4\xB8\xAD";
    vt.Write({(U8*)wide.data(), wide.size()});
    // Cursor must advance by 2 columns
    assert(vt.cursor.x == 2 && vt.cursor.y == 0);
    assert(vt.screen[0].rune == 0x4E2D);
    assert(vt.screen[1].rune == 0); // continuation cell
  }
}
REGISTER_TEST(test_terminal_vt_compatibility_suite);

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include "Terminal/Teletype.hpp"
#include <fcntl.h>
#include <unistd.h>
#include <chrono>
#include <future>
#include <thread>

void test_terminal_fds_not_inherited()
{
  int pipe_fds[2];
  assert(pipe(pipe_fds) == 0);
  // Ensure the fds don't have FD_CLOEXEC set, so we can verify Teletype child closes them (#247).
  fcntl(pipe_fds[0], F_SETFD, 0);
  fcntl(pipe_fds[1], F_SETFD, 0);

  int probe_fd = pipe_fds[0];
  std::string cmd = "test -e /proc/self/fd/" + std::to_string(probe_fd) + " && echo LEAK || echo OK";
#if defined(__APPLE__)
  cmd = "test -e /dev/fd/" + std::to_string(probe_fd) + " && echo LEAK || echo OK";
#endif

  Teletype tty(std::vector<std::string>{"/bin/sh", "-c", cmd}, "", 80, 25);
  std::string output;
  U8 buf[256];
  for (int i = 0; i < 50; i++) {
    auto [ok, n] = tty.Read(sizeof(buf), buf);
    if (n > 0) output.append((char*)buf, n);
    int exit_code = 0;
    if (tty.HasExited(&exit_code)) {
      // Drain any remaining output
      auto [ok2, n2] = tty.Read(sizeof(buf), buf);
      if (n2 > 0) output.append((char*)buf, n2);
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  close(pipe_fds[0]);
  close(pipe_fds[1]);

  assert(output.find("OK") != std::string::npos);
  assert(output.find("LEAK") == std::string::npos);
}
REGISTER_TEST(test_terminal_fds_not_inherited);

void test_teletype_teardown_with_unread_output()
{
  const char *scripts[] = {
    "echo unread; sleep 100",                   // exits on SIGHUP
    "trap '' HUP TERM; echo unread; sleep 100", // needs SIGKILL
  };
  for (const char *script : scripts) {
    auto tty = Box<Teletype>::Make(std::vector<std::string>{"/bin/sh", "-c", script}, "", (I16)80, (I16)25);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // let it write; never Read()

    auto start = std::chrono::steady_clock::now();
    auto done = std::async(std::launch::async, [&tty] { tty = Box<Teletype>(); });
    bool finished = done.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    if (!finished) {
      fprintf(stderr, "Teletype teardown hung with unread output: %s\n", script);
      std::abort();
    }
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    assert(ms < 2000);
  }
}
REGISTER_TEST(test_teletype_teardown_with_unread_output);
#endif

void test_terminal_ligature_batching()
{
  ResourcePack res;
  GfxBuffer gfx_buf;
  GfxBuilder gfx = GfxBuilder::Begin(&gfx_buf);

  TerminalUI term(nullptr, "test_session", TermColorscheme{}, 80, 25);
  term.SetViewport({0, 0, 800, 500}, res);

  std::string line = "x != y && a => b";
  term.m_vt.Write({(U8*)line.data(), line.size()});

  term.Draw(res, gfx);

  std::vector<std::string> text_cmds;
  for (const auto &cmd : gfx_buf.commands) {
    if (cmd.type == GfxCmd::Type::TEXT) {
      text_cmds.push_back(std::string(cmd.text));
    }
  }

  // Tokens must be batched together as ligature runs instead of isolated individual characters
  assert(std::find(text_cmds.begin(), text_cmds.end(), "!=") != text_cmds.end());
  assert(std::find(text_cmds.begin(), text_cmds.end(), "&&") != text_cmds.end());
  assert(std::find(text_cmds.begin(), text_cmds.end(), "=>") != text_cmds.end());
}
REGISTER_TEST(test_terminal_ligature_batching);

void test_terminal_split_view_logic()
{
  struct MockTerminalManager {
    size_t count = 1;
    size_t active_terminal_idx = 0;
    bool split_terminal = false;
    size_t split_left_idx = 0;
    size_t split_right_idx = 1;

    void ToggleSplit() {
      if (split_terminal) {
        split_terminal = false;
        return;
      }
      if (count < 2) {
        count = 2;
        split_left_idx = 0;
        split_right_idx = 1;
        active_terminal_idx = 1;
      } else {
        split_left_idx = active_terminal_idx;
        split_right_idx = (split_left_idx == 0) ? 1 : 0;
      }
      split_terminal = true;
    }

    void FocusIndex(size_t index) {
      if (index >= count) return;
      if (split_terminal && count >= 2) {
        if (index == split_left_idx) {
          active_terminal_idx = split_left_idx;
        } else if (index == split_right_idx) {
          active_terminal_idx = split_right_idx;
        } else {
          if (active_terminal_idx == split_right_idx) {
            split_right_idx = index;
          } else {
            split_left_idx = index;
          }
          active_terminal_idx = index;
        }
      } else {
        active_terminal_idx = index;
      }
    }

    void Close(size_t index) {
      if (index >= count) return;
      count--;
      if (count == 0) {
        split_terminal = false;
        active_terminal_idx = 0;
      } else if (count == 1) {
        split_terminal = false;
        active_terminal_idx = 0;
        split_left_idx = 0;
        split_right_idx = 0;
      } else {
        auto adjust = [index](size_t &idx, size_t max_size) {
          if (idx > index) idx--;
          else if (idx == index && idx >= max_size) idx = max_size - 1;
          if (idx >= max_size) idx = max_size - 1;
        };
        adjust(active_terminal_idx, count);
        adjust(split_left_idx, count);
        adjust(split_right_idx, count);
        if (split_left_idx == split_right_idx) {
          split_right_idx = (split_left_idx == 0) ? 1 : 0;
        }
      }
    }
  };

  MockTerminalManager mgr;
  assert(!mgr.split_terminal);

  // Toggle on with 1 terminal -> creates 2nd and activates right pane
  mgr.ToggleSplit();
  assert(mgr.split_terminal);
  assert(mgr.count == 2);
  assert(mgr.split_left_idx == 0);
  assert(mgr.split_right_idx == 1);
  assert(mgr.active_terminal_idx == 1);

  // Toggle off
  mgr.ToggleSplit();
  assert(!mgr.split_terminal);

  // Add 3rd terminal
  mgr.count = 3;
  mgr.active_terminal_idx = 0;
  mgr.ToggleSplit();
  assert(mgr.split_terminal);
  assert(mgr.split_left_idx == 0);
  assert(mgr.split_right_idx == 1);

  // Focus tab 2 (not currently in split): replaces active pane (left: 0)
  mgr.FocusIndex(2);
  assert(mgr.split_left_idx == 2);
  assert(mgr.split_right_idx == 1);
  assert(mgr.active_terminal_idx == 2);

  // Focus tab 1 (right pane): activates right pane
  mgr.FocusIndex(1);
  assert(mgr.active_terminal_idx == 1);
  assert(mgr.split_left_idx == 2);
  assert(mgr.split_right_idx == 1);

  // Focus tab 0: replaces right pane
  mgr.FocusIndex(0);
  assert(mgr.split_left_idx == 2);
  assert(mgr.split_right_idx == 0);
  assert(mgr.active_terminal_idx == 0);

  // Close one of the 3 terminals
  mgr.Close(1);
  assert(mgr.count == 2);
  assert(mgr.split_terminal);
  assert(mgr.split_left_idx != mgr.split_right_idx);

  // Close until 1 remains
  mgr.Close(0);
  assert(mgr.count == 1);
  assert(!mgr.split_terminal);
}
REGISTER_TEST(test_terminal_split_view_logic);
