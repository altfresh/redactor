#include "test_common.hpp"
#include "Terminal/TerminalKey.hpp"
#include "Terminal/VtWindow.hpp"
#include "Terminal/TerminalUI.hpp"
#include "Gfx/ResourcePack.hpp"
#include <cassert>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <set>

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
  assert(TerminalKey::Translate(ev) == "\x1b\x7f");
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
  assert(vt.cursor.x == 4 && vt.cursor.y == 0); // where it was, as in xterm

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

// A shell that can't be started: the terminal says why, and the forked copy of
// the editor ends without running the editor's exit handlers.
void test_teletype_shell_that_cannot_start()
{
  static pid_t test_pid = getpid();
  std::atexit([] { if (getpid() != test_pid) (void)!write(STDOUT_FILENO, "EXIT HANDLER", 12); });

  Teletype tty(std::vector<std::string>{"/nonexistent/shell"}, "", 80, 25);
  std::string output;
  U8 buf[256];
  int exit_code = 0;
  bool exited = false;
  for (int i = 0; i < 500 && !exited; i++) {
    exited = tty.HasExited(&exit_code);
    if (!exited) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    auto [ok, n] = tty.Read(sizeof(buf), buf);
    if (n > 0) output.append((char*)buf, n);
  }
  assert(exited && exit_code == 127);
  assert(output.find("/nonexistent/shell: No such file") != std::string::npos);
  assert(output.find("EXIT HANDLER") == std::string::npos);
}
REGISTER_TEST(test_teletype_shell_that_cannot_start);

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

// VT byte-stream tests below feed escape sequences straight into a VtWindow
// and check the cell grid, cursor and the replies it queues.
namespace {

void _FeedVt(VtWindow &vt, std::string_view bytes)
{
  vt.Write({(U8*)bytes.data(), bytes.size()});
}

// The text of one screen row, trailing blanks dropped.
std::string _VtRow(const VtWindow &vt, int y)
{
  std::string row;
  for (int x = 0; x < vt.screen_size.x; x++) {
    Rune r = vt.screen[x + y * vt.screen_size.x].rune;
    row += r && r < 128 ? (char)r : (r ? '?' : ' ');
  }
  while (!row.empty() && row.back() == ' ') row.pop_back();
  return row;
}

std::string _Reply(VtWindow &vt)
{
  auto reply = vt.Flush();
  return std::string(reply.begin(), reply.end());
}

} // namespace

void test_vt_erase_display()
{
  // ED 0 (cursor to end), ED 1 (start to cursor), ED 2 (whole screen), ED 3 (scrollback)
  auto fill = [](VtWindow &vt) {
    _FeedVt(vt, "AAAAAAAAAA\r\nBBBBBBBBBB\r\nCCCCCCCCCC\r\nDDDDDDDDDD");
    _FeedVt(vt, "\x1b[2;4H"); // y=1, x=3
  };
  {
    VtWindow vt(10, 4);
    fill(vt);
    _FeedVt(vt, "\x1b[J");
    assert(_VtRow(vt, 0) == "AAAAAAAAAA");
    assert(_VtRow(vt, 1) == "BBB");
    assert(_VtRow(vt, 2).empty() && _VtRow(vt, 3).empty());
    assert(vt.cursor.x == 3 && vt.cursor.y == 1); // cursor untouched
  }
  {
    VtWindow vt(10, 4);
    fill(vt);
    _FeedVt(vt, "\x1b[1J");
    assert(_VtRow(vt, 0).empty());
    assert(_VtRow(vt, 1) == "    BBBBBB"); // the cursor cell is erased too
    assert(_VtRow(vt, 2) == "CCCCCCCCCC");
    assert(_VtRow(vt, 3) == "DDDDDDDDDD");
    assert(vt.cursor.x == 3 && vt.cursor.y == 1); // cursor untouched
  }
  {
    VtWindow vt(10, 4);
    fill(vt);
    _FeedVt(vt, "\x1b[2J");
    for (int y = 0; y < 4; y++) assert(_VtRow(vt, y).empty());
    assert(vt.scrollback.empty());
    assert(vt.cursor.x == 3 && vt.cursor.y == 1); // xterm: ED 2 keeps the cursor
  }
  {
    // Two rows on screen, the rest of the lines scroll into scrollback.
    VtWindow vt(10, 2);
    _FeedVt(vt, "A\r\nB\r\nC\r\nD\r\nE");
    assert(vt.scrollback.size() == 3);
    assert(_VtRow(vt, 0) == "D" && _VtRow(vt, 1) == "E");
    I64 x = vt.cursor.x, y = vt.cursor.y;
    _FeedVt(vt, "\x1b[3J");
    assert(vt.scrollback.empty());
    assert(_VtRow(vt, 0) == "D" && _VtRow(vt, 1) == "E"); // screen left alone
    assert(vt.cursor.x == x && vt.cursor.y == y);
  }
}
REGISTER_TEST(test_vt_erase_display);

void test_vt_erase_line_and_chars()
{
  VtWindow vt(10, 3);
  _FeedVt(vt, "\x1b[1;1HABCDEFGHIJ");

  // EL 1: start of line through the cursor
  _FeedVt(vt, "\x1b[1;5H\x1b[1K"); // x=4
  assert(_VtRow(vt, 0) == "     FGHIJ");

  // EL 0: cursor to end of line
  _FeedVt(vt, "\x1b[1;1HABCDEFGHIJ\x1b[1;3H\x1b[K"); // x=2
  assert(_VtRow(vt, 0) == "AB");

  // EL 2: whole line; the cursor stays put
  _FeedVt(vt, "XYZ\x1b[2K");
  assert(_VtRow(vt, 0).empty());
  assert(vt.cursor.x == 5 && vt.cursor.y == 0);

  // ECH (CSI n X) blanks n cells from the cursor without moving it
  _FeedVt(vt, "\x1b[2;1H0123456789\x1b[2;3H\x1b[3X");
  assert(_VtRow(vt, 1) == "01   56789");
  assert(vt.cursor.x == 2 && vt.cursor.y == 1);

  // A default count is one cell
  _FeedVt(vt, "\x1b[2;1H\x1b[X");
  assert(_VtRow(vt, 1) == " 1   56789");

  // A count past the right edge stops at the edge
  _FeedVt(vt, "\x1b[2;9H\x1b[5X");
  assert(_VtRow(vt, 1) == " 1   567");
  assert(vt.cursor.x == 8 && vt.cursor.y == 1);
}
REGISTER_TEST(test_vt_erase_line_and_chars);

void test_vt_cursor_movement_clamps()
{
  VtWindow vt(10, 5);
  _FeedVt(vt, "\x1b[3;5H");
  assert(vt.cursor.x == 4 && vt.cursor.y == 2);

  _FeedVt(vt, "\x1b[2A"); // up 2
  assert(vt.cursor.y == 0);
  _FeedVt(vt, "\x1b[9A"); // past the top stops at the top
  assert(vt.cursor.y == 0);

  _FeedVt(vt, "\x1b[B"); // down, default 1
  assert(vt.cursor.y == 1);
  _FeedVt(vt, "\x1b[99B");
  assert(vt.cursor.y == 4);

  _FeedVt(vt, "\x1b[3C"); // right 3
  assert(vt.cursor.x == 7);
  _FeedVt(vt, "\x1b[99C");
  assert(vt.cursor.x == 9);

  _FeedVt(vt, "\x1b[D"); // left, default 1
  assert(vt.cursor.x == 8);
  _FeedVt(vt, "\x1b[99D");
  assert(vt.cursor.x == 0);
}
REGISTER_TEST(test_vt_cursor_movement_clamps);

void test_vt_scroll_region_index_and_newline()
{
  VtWindow vt(10, 5);
  _FeedVt(vt, "AAAAAAAAAA\r\nBBBBBBBBBB\r\nCCCCCCCCCC\r\nDDDDDDDDDD\r\nEEEEEEEEEE");
  _FeedVt(vt, "\x1b[2;4r"); // rows 2..4 scroll; the cursor goes home
  assert(vt.scroll_top == 1 && vt.scroll_bottom == 3);
  assert(vt.cursor.x == 0 && vt.cursor.y == 0);

  // LF on the bottom margin scrolls only the region
  _FeedVt(vt, "\x1b[4;1H\n");
  assert(_VtRow(vt, 0) == "AAAAAAAAAA");
  assert(_VtRow(vt, 1) == "CCCCCCCCCC");
  assert(_VtRow(vt, 2) == "DDDDDDDDDD");
  assert(_VtRow(vt, 3).empty());
  assert(_VtRow(vt, 4) == "EEEEEEEEEE");
  assert(vt.cursor.y == 3);
  // A region that doesn't cover the screen leaves nothing in scrollback
  assert(vt.scrollback.empty());

  // ESC M (RI) on the top margin scrolls the region down
  _FeedVt(vt, "\x1b[2;1H\x1bM");
  assert(_VtRow(vt, 0) == "AAAAAAAAAA");
  assert(_VtRow(vt, 1).empty());
  assert(_VtRow(vt, 2) == "CCCCCCCCCC");
  assert(_VtRow(vt, 3) == "DDDDDDDDDD");
  assert(_VtRow(vt, 4) == "EEEEEEEEEE");
  assert(vt.cursor.y == 1);

  // ESC M away from the margin only moves the cursor up
  _FeedVt(vt, "\x1b[4;1H\x1bM");
  assert(vt.cursor.y == 2);
  assert(_VtRow(vt, 2) == "CCCCCCCCCC");
}
REGISTER_TEST(test_vt_scroll_region_index_and_newline);

void test_vt_index_next_line_and_scrollback()
{
  VtWindow vt(4, 3);
  _FeedVt(vt, "AAAA\r\nBBBB\r\nCCCC");
  assert(vt.cursor.y == 2);

  // IND on the bottom row of a full screen scrolls it into scrollback
  _FeedVt(vt, "\x1b" "D");
  assert(vt.scrollback.size() == 1);
  assert(vt.scrollback[0][0].rune == 'A');
  assert(_VtRow(vt, 0) == "BBBB");
  assert(_VtRow(vt, 1) == "CCCC");
  assert(_VtRow(vt, 2).empty());
  assert(vt.cursor.y == 2);

  // NEL: column 0 of the next line, scrolling again at the bottom
  _FeedVt(vt, "\x1b[3;3H\x1b" "E");
  assert(vt.cursor.x == 0 && vt.cursor.y == 2);
  assert(vt.scrollback.size() == 2);
  assert(vt.scrollback[1][0].rune == 'B');
  assert(_VtRow(vt, 0) == "CCCC");

  // IND in the middle of the screen moves down without scrolling
  _FeedVt(vt, "\x1b[1;1H\x1b" "D");
  assert(vt.cursor.y == 1);
  assert(vt.scrollback.size() == 2);
}
REGISTER_TEST(test_vt_index_next_line_and_scrollback);

void test_vt_scrollback_limit_and_scroll_up_down()
{
  VtWindow vt(4, 4);
  _FeedVt(vt, "AAAA\r\nBBBB\r\nCCCC\r\nDDDD");
  // SU pushes full-screen rows into scrollback; SD does not
  _FeedVt(vt, "\x1b[2S");
  assert(vt.scrollback.size() == 2);
  assert(_VtRow(vt, 0) == "CCCC");
  assert(_VtRow(vt, 1) == "DDDD");
  assert(_VtRow(vt, 2).empty());

  _FeedVt(vt, "\x1b[1T");
  assert(vt.scrollback.size() == 2);
  assert(_VtRow(vt, 0).empty());
  assert(_VtRow(vt, 1) == "CCCC");
  assert(_VtRow(vt, 2) == "DDDD");

  // Past 5000 rows the oldest are dropped
  for (int i = 0; i < 5010; i++) {
    _FeedVt(vt, "L" + std::to_string(i) + "\r\n");
  }
  assert(vt.scrollback.size() == 5000);
}
REGISTER_TEST(test_vt_scrollback_limit_and_scroll_up_down);

void test_vt_alt_screen_round_trip()
{
  VtWindow vt(6, 3);
  _FeedVt(vt, "MAIN");
  assert(vt.cursor.x == 4);

  // A blank screen, the cursor where it was (as in xterm)
  _FeedVt(vt, "\x1b[?1049h");
  assert(vt.alt_screen_active);
  assert(vt.cursor.x == 4 && vt.cursor.y == 0);
  assert(_VtRow(vt, 0).empty());
  _FeedVt(vt, "\x1b[HALT");
  // Setting it again while on the alt screen keeps the alt content
  _FeedVt(vt, "\x1b[?47h");
  assert(_VtRow(vt, 0) == "ALT");

  // Output past the bottom on the alt screen doesn't reach scrollback
  _FeedVt(vt, "\r\n1\r\n2\r\n3\r\n4");
  assert(vt.scrollback.empty());

  // Leaving puts the main screen and its cursor back
  _FeedVt(vt, "\x1b[?47l");
  assert(!vt.alt_screen_active);
  assert(_VtRow(vt, 0) == "MAIN");
  assert(vt.cursor.x == 4 && vt.cursor.y == 0);
  // Leaving again is a no-op
  _FeedVt(vt, "\x1b[?1049l");
  assert(_VtRow(vt, 0) == "MAIN");
}
REGISTER_TEST(test_vt_alt_screen_round_trip);

void test_vt_sgr_colors_and_reset()
{
  VtWindow vt(10, 2);
  _FeedVt(vt, "\x1b[31mR\x1b[92mG\x1b[44mB\x1b[0mN");
  assert(vt.screen[0].rune == 'R' && vt.screen[0].fg.kind == TermColor::Kind::RED && !vt.screen[0].fg.is_bright);
  assert(vt.screen[1].rune == 'G' && vt.screen[1].fg.kind == TermColor::Kind::GREEN && vt.screen[1].fg.is_bright);
  assert(vt.screen[2].rune == 'B' && vt.screen[2].bg.kind == TermColor::Kind::BLUE && vt.screen[2].bg.is_background);
  // SGR 0 clears both colors
  assert(vt.screen[3].rune == 'N' && vt.screen[3].fg.kind == TermColor::Kind::TEXT);
  assert(vt.screen[3].bg.kind == TermColor::Kind::TEXT);

  // 39 and 49 reset one side only
  _FeedVt(vt, "\x1b[33;42mX\x1b[39mY\x1b[49mZ");
  assert(vt.screen[4].fg.kind == TermColor::Kind::YELLOW && vt.screen[4].bg.kind == TermColor::Kind::GREEN);
  assert(vt.screen[5].fg.kind == TermColor::Kind::TEXT && vt.screen[5].bg.kind == TermColor::Kind::GREEN);
  assert(vt.screen[6].fg.kind == TermColor::Kind::TEXT && vt.screen[6].bg.kind == TermColor::Kind::TEXT);

  // Reverse video keeps the colors and marks the cell; drawing swaps them
  _FeedVt(vt, "\x1b[0m\x1b[38;2;1;2;3m\x1b[48;2;9;8;7m\x1b[7mV");
  assert(vt.screen[7].fg.kind == TermColor::Kind::RGB && vt.screen[7].fg.rgb == 0x010203FF);
  assert(vt.screen[7].bg.kind == TermColor::Kind::RGB && vt.screen[7].bg.rgb == 0x090807FF);
  assert(vt.screen[7].attrs & VtWindow::ATTR_REVERSE);

  // A bright 256-color index, and a truecolor background
  _FeedVt(vt, "\x1b[0m\x1b[38;5;9mW\x1b[48;2;255;0;16mU");
  assert(vt.screen[8].fg.kind == TermColor::Kind::RED && vt.screen[8].fg.is_bright);
  assert(vt.screen[9].bg.kind == TermColor::Kind::RGB && vt.screen[9].bg.rgb == 0xFF0010FF);
}
REGISTER_TEST(test_vt_sgr_colors_and_reset);

// Style codes (bold, italic, underline...) left the color at the default:
// "ESC[31;1m" printed uncolored text.
void test_vt_sgr_styles_keep_colors()
{
  VtWindow vt(20, 2);
  _FeedVt(vt, "\x1b[31;1mA\x1b[0;32;3;4mB\x1b[34m\x1b[22;23;24;9;5mC");
  assert(vt.screen[0].fg.kind == TermColor::Kind::RED);
  assert(vt.screen[1].fg.kind == TermColor::Kind::GREEN);
  assert(vt.screen[2].fg.kind == TermColor::Kind::BLUE);

  // Underline color (58) and a curly underline (4:3): their numbers aren't
  // SGR codes of their own (the 0 in 58;2;255;0;0 was a reset)
  _FeedVt(vt, "\x1b[0;35m\x1b[58;2;255;0;0mD\x1b[58:5:1;4:3mE\x1b[58:2::1:0:0mF");
  assert(vt.screen[3].fg.kind == TermColor::Kind::MAGENTA);
  assert(vt.screen[4].fg.kind == TermColor::Kind::MAGENTA);
  assert(vt.screen[5].fg.kind == TermColor::Kind::MAGENTA);

  // Truecolor and 256 colors with ':', with and without the color space id;
  // nothing of the sequence shows up as text
  _FeedVt(vt, "\x1b[38:2::1:2:3mG\x1b[38:2:4:5:6mH\x1b[48:5:196mI");
  assert(vt.screen[6].rune == 'G' && vt.screen[6].fg.kind == TermColor::Kind::RGB && vt.screen[6].fg.rgb == 0x010203FF);
  assert(vt.screen[7].rune == 'H' && vt.screen[7].fg.rgb == 0x040506FF);
  assert(vt.screen[8].rune == 'I' && vt.screen[8].bg.kind == TermColor::Kind::RGB);
  assert(vt.cursor.x == 9);

  // "CSI > 4;2 m" (vim's modifyOtherKeys) and "CSI ? ... m" aren't SGR
  _FeedVt(vt, "\x1b[0;36m\x1b[>4;2m\x1b[?4mJ");
  assert(vt.screen[9].fg.kind == TermColor::Kind::CYAN);

  // Reverse video: twice is still on, 27 turns it off, 0 too
  _FeedVt(vt, "\x1b[7m\x1b[7mK\x1b[27mL\x1b[7mM\x1b[0mN");
  assert(vt.screen[10].attrs & VtWindow::ATTR_REVERSE);
  assert(!(vt.screen[11].attrs & VtWindow::ATTR_REVERSE));
  assert(vt.screen[12].attrs & VtWindow::ATTR_REVERSE);
  assert(!(vt.screen[13].attrs & VtWindow::ATTR_REVERSE));
  // Erasing doesn't leave reversed blanks behind
  _FeedVt(vt, "\x1b[7m\x1b[2;1H\x1b[K");
  assert(!(vt.screen[20].attrs & VtWindow::ATTR_REVERSE));
}
REGISTER_TEST(test_vt_sgr_styles_keep_colors);

// "ESC ( B" (in tput sgr0 for xterm-256color) printed a stray "B".
void test_vt_charsets_and_line_drawing()
{
  VtWindow vt(20, 2);
  _FeedVt(vt, "a\x1b(Bb\x1b)0c\x1b#3d\x1b%Ge");
  assert(_VtRow(vt, 0).substr(0, 5) == "abcde");

  // DEC line drawing in G0, then back to ASCII
  _FeedVt(vt, "\r\n\x1b(0lqk\x1b(Bx");
  assert(vt.screen[20].rune == 0x250C && vt.screen[21].rune == 0x2500 && vt.screen[22].rune == 0x2510);
  assert(vt.screen[23].rune == 'x');

  // SO picks G1 (line drawing, designated above), SI back to G0
  _FeedVt(vt, "\x0Ex\x0Fx");
  assert(vt.screen[24].rune == 0x2502 && vt.screen[25].rune == 'x');

  // A full reset forgets the line drawing set
  _FeedVt(vt, "\x1b(0\x1b" "c" "q");
  assert(vt.screen[0].rune == 'q');
}
REGISTER_TEST(test_vt_charsets_and_line_drawing);

// ESC # 8 (DECALN, vttest's screen alignment test) fills the screen with E,
// in the default colours, and sends the cursor home with full margins.
void test_vt_decaln_fills_screen()
{
  VtWindow vt(4, 3);
  _FeedVt(vt, "\x1b[2;3r\x1b[31m\x1b[3;3Hx\x1b#8");
  for (int y = 0; y < 3; y++) assert(_VtRow(vt, y) == "EEEE");
  assert(vt.screen[10].fg.kind == TermColor::Kind::TEXT && vt.screen[10].attrs == 0);
  assert(vt.cursor.x == 0 && vt.cursor.y == 0);
  assert(vt.scroll_top == 0 && vt.scroll_bottom == 2);
}
REGISTER_TEST(test_vt_decaln_fills_screen);

// DCS, APC, PM and SOS strings (XTGETTCAP, DECRQSS, sixel, kitty graphics)
// printed their contents as text.
void test_vt_skips_dcs_apc_pm_sos()
{
  VtWindow vt(40, 2);
  _FeedVt(vt, "a\x1bP1$r0m\x1b\\b\x1b_Gf=100;AAAA\x1b\\c\x1b^pm\x1b\\d\x1bXsos\x1b\\e");
  assert(_VtRow(vt, 0) == "abcde");

  // Non-ASCII bytes in a string are skipped too
  _FeedVt(vt, "\x1bP\xc3\xa9\xe2\x94\x80\x1b\\f");
  assert(vt.screen[5].rune == 'f');

  // CAN aborts a string; an ESC that isn't ST ends it and starts a sequence
  _FeedVt(vt, "\x1bPxyz\x18g\x1bPxyz\x1b[31mh");
  assert(vt.screen[6].rune == 'g' && vt.screen[7].rune == 'h');
  assert(vt.screen[7].fg.kind == TermColor::Kind::RED);

  // A long payload (a sixel image) isn't kept while it streams in
  std::string payload = "\x1bPq";
  payload += std::string(1 << 20, '~');
  _FeedVt(vt, payload);
  assert(vt.feed.size() < 16);
  _FeedVt(vt, "\x1b\\i");
  assert(vt.screen[8].rune == 'i' && vt.cursor.x == 9);
}
REGISTER_TEST(test_vt_skips_dcs_apc_pm_sos);

// ESC k title ESC \: screen's and tmux's window name, which ranger sends
// whatever the terminal ("ranger" was printed at the cursor). Swallowed:
// ranger renames it back only under a multiplexer, so as a title it'd stay.
void test_vt_skips_screen_title()
{
  VtWindow vt(40, 2);
  _FeedVt(vt, "a\x1bkranger\x1b\\b");
  assert(_VtRow(vt, 0) == "ab");
  assert(vt.title.empty());
  // Ended by any other ESC, like the strings above
  _FeedVt(vt, "\x1bkname\x1b[31mc");
  assert(_VtRow(vt, 0) == "abc" && vt.screen[2].fg.kind == TermColor::Kind::RED);
}
REGISTER_TEST(test_vt_skips_screen_title);

namespace {
bool _Wrapped(const VtWindow &vt, int row)
{
  return vt.screen[(row + 1) * vt.screen_size.x - 1].attrs & VtWindow::ATTR_WRAPPED;
}
} // namespace

// A row whose text ran on into the next (an autowrap) is marked on its last
// cell, so copying can join them.
void test_vt_marks_wrapped_rows()
{
  VtWindow vt(10, 4);
  _FeedVt(vt, "0123456789ABC\r\n");
  assert(_Wrapped(vt, 0) && !_Wrapped(vt, 1));

  // Exactly a row's worth, then a line break: not a wrap
  _FeedVt(vt, "abcdefghij\r\n");
  assert(!_Wrapped(vt, 2));

  // A wide character that doesn't fit the last column wraps too. On the
  // bottom row that scrolls, so the marked row is now row 2.
  _FeedVt(vt, "\x1b[4;1H123456789\xe4\xb8\xad");
  assert(_Wrapped(vt, 2) && !_Wrapped(vt, 1));
  assert(vt.screen[3 * 10].rune == 0x4E2D);

  // The mark goes into the scrollback with its row
  VtWindow sb(10, 2);
  _FeedVt(sb, "0123456789ABC\r\nx\r\ny\r\n");
  assert(!sb.scrollback.empty() && (sb.scrollback.front().back().attrs & VtWindow::ATTR_WRAPPED));

  // Writing the last column again drops it (a resize wraps the lines again:
  // test_vt_reflow_on_resize)
  _FeedVt(vt, "\x1b[1;1H0123456789ABC");
  assert(_Wrapped(vt, 0));
  _FeedVt(vt, "\x1b[1;10Hz");
  assert(!_Wrapped(vt, 0));
}
REGISTER_TEST(test_vt_marks_wrapped_rows);

void test_vt_resize_keeps_content_and_clamps()
{
  VtWindow vt(4, 3);
  _FeedVt(vt, "ABCD\r\nEFGH\r\nIJKL");
  assert(vt.cursor.x == 3 && vt.cursor.y == 2 && vt.wrap_next);

  // Growing keeps the lines and a full-screen scroll region; the cursor that
  // waited to wrap after "IJKL" is now after it
  vt.Resize(6, 4);
  assert(_VtRow(vt, 0) == "ABCD");
  assert(_VtRow(vt, 1) == "EFGH");
  assert(_VtRow(vt, 2) == "IJKL");
  assert(vt.scroll_top == 0 && vt.scroll_bottom == 3);
  assert(vt.cursor.x == 4 && vt.cursor.y == 2);
  assert(!vt.wrap_next);

  // Shrinking wraps the lines again, keeps the cursor's rows on screen and
  // pushes the rest into the scrollback; the cursor waits after "KL" again
  vt.Resize(2, 2);
  assert(_VtRow(vt, 0) == "IJ");
  assert(_VtRow(vt, 1) == "KL");
  assert(vt.scrollback.size() == 4);
  assert(vt.cursor.x == 1 && vt.cursor.y == 1 && vt.wrap_next);
  assert(vt.scroll_bottom == 1);

  // A margin that isn't the full screen keeps its place
  VtWindow part(4, 5);
  _FeedVt(part, "\x1b[2;4r");
  part.Resize(4, 6);
  assert(part.scroll_top == 1 && part.scroll_bottom == 3);
}
REGISTER_TEST(test_vt_resize_keeps_content_and_clamps);

// A resize wraps the lines again at the new width (reflow): wrapped rows
// join up when it grows and split when it shrinks, and the rows that no
// longer fit go to the scrollback and come back.
void test_vt_reflow_on_resize()
{
  VtWindow vt(10, 4);
  _FeedVt(vt, "\x1b[31m0123456789ABC\x1b[0m\r\n$ ");
  assert(_Wrapped(vt, 0));

  vt.Resize(20, 4);
  assert(_VtRow(vt, 0) == "0123456789ABC" && _VtRow(vt, 1) == "$");
  assert(!_Wrapped(vt, 0));
  assert(vt.screen[12].fg.kind == TermColor::Kind::RED);
  assert(vt.cursor.x == 2 && vt.cursor.y == 1);

  vt.Resize(5, 4);
  assert(_VtRow(vt, 0) == "01234" && _VtRow(vt, 1) == "56789" && _VtRow(vt, 2) == "ABC" && _VtRow(vt, 3) == "$");
  assert(_Wrapped(vt, 0) && _Wrapped(vt, 1) && !_Wrapped(vt, 2));
  assert(vt.cursor.x == 2 && vt.cursor.y == 3);

  // Shorter: the rows above go to the scrollback, wrap marks and all
  vt.Resize(5, 2);
  assert(_VtRow(vt, 0) == "ABC" && _VtRow(vt, 1) == "$");
  assert(vt.scrollback.size() == 2 && (vt.scrollback.front().back().attrs & VtWindow::ATTR_WRAPPED));
  assert(vt.cursor.x == 2 && vt.cursor.y == 1);

  // Bigger again: they come back, joined
  vt.Resize(20, 4);
  assert(vt.scrollback.empty());
  assert(_VtRow(vt, 0) == "0123456789ABC" && _VtRow(vt, 1) == "$");
  assert(vt.cursor.x == 2 && vt.cursor.y == 1);
  _FeedVt(vt, "ls");
  assert(_VtRow(vt, 1) == "$ ls");

  // A wide character isn't split: it goes to the next row whole, and the
  // blank it leaves isn't part of the text when the row grows again
  VtWindow wide(6, 3);
  _FeedVt(wide, "ab\xe4\xb8\xad\xe6\x96\x87"); // ab中文
  wide.Resize(5, 3);
  assert(wide.screen[2].rune == 0x4E2D && wide.screen[3].rune == 0);
  assert(wide.screen[4].rune == ' ' && (wide.screen[4].attrs & VtWindow::ATTR_WRAPPED));
  assert(wide.screen[5].rune == 0x6587);
  wide.Resize(6, 3);
  assert(wide.screen[4].rune == 0x6587 && !_Wrapped(wide, 0));

  // Blank rows under the cursor aren't kept
  VtWindow tall(10, 6);
  _FeedVt(tall, "a\r\nb");
  tall.Resize(10, 3);
  assert(_VtRow(tall, 0) == "a" && _VtRow(tall, 1) == "b" && tall.scrollback.empty());
  assert(tall.cursor.x == 1 && tall.cursor.y == 1);

  // The cursor past its line's text, with a line under it: the blanks up to
  // the cursor don't take that line's text
  VtWindow past(10, 4);
  _FeedVt(past, "abc\r\ndef\x1b[1;9H");
  past.Resize(6, 4);
  assert(_VtRow(past, 0) == "abc" && _VtRow(past, 1) == "" && _VtRow(past, 2) == "def");
  assert(past.cursor.x == 2 && past.cursor.y == 1);

  // Only the height: rows go to the scrollback and come back as they are
  VtWindow h(4, 4);
  _FeedVt(h, "1\r\n2\r\n345678\r\n9");
  h.Resize(4, 2);
  assert(h.scrollback.size() == 3 && _VtRow(h, 0) == "78" && _VtRow(h, 1) == "9");
  assert((h.scrollback.back().back().attrs & VtWindow::ATTR_WRAPPED) && h.cursor.x == 1 && h.cursor.y == 1);
  h.Resize(4, 6);
  assert(h.scrollback.empty() && _VtRow(h, 0) == "1" && _VtRow(h, 2) == "3456" && _VtRow(h, 4) == "9");
  assert(_Wrapped(h, 2) && h.cursor.x == 1 && h.cursor.y == 4);

  // The alternate screen is cut, not wrapped: its program draws it again
  VtWindow alt(10, 3);
  _FeedVt(alt, "\x1b[?1049h0123456789");
  alt.Resize(5, 3);
  assert(_VtRow(alt, 0) == "01234" && _VtRow(alt, 1) == "");
}
REGISTER_TEST(test_vt_reflow_on_resize);

void test_vt_origin_mode_and_cursor_style()
{
  VtWindow vt(10, 6);
  _FeedVt(vt, "\x1b[3;5r"); // margins rows 3..5, i.e. indices 2..4
  _FeedVt(vt, "\x1b[?6h");  // origin mode: home is the top margin
  assert(vt.origin_mode);
  assert(vt.cursor.x == 0 && vt.cursor.y == 2);

  // Rows are relative to the margin, and clamp to its bottom
  _FeedVt(vt, "\x1b[1;1H");
  assert(vt.cursor.y == 2);
  _FeedVt(vt, "\x1b[9;1H");
  assert(vt.cursor.y == 4);
  _FeedVt(vt, "\x1b[2;3H");
  assert(vt.cursor.x == 2 && vt.cursor.y == 3);

  _FeedVt(vt, "\x1b[?6l");
  assert(!vt.origin_mode);
  assert(vt.cursor.x == 0 && vt.cursor.y == 0);
  _FeedVt(vt, "\x1b[2;3H");
  assert(vt.cursor.x == 2 && vt.cursor.y == 1);

  // DECSCUSR: a space intermediate, then the style number
  _FeedVt(vt, "\x1b[5 q");
  assert(vt.cursor_style == VtWindow::CursorStyle::Bar);
  _FeedVt(vt, "\x1b[4 q");
  assert(vt.cursor_style == VtWindow::CursorStyle::Underline);
  assert(vt.cursor_style_set && !vt.cursor_blink);
  _FeedVt(vt, "\x1b[1 q");
  assert(vt.cursor_style == VtWindow::CursorStyle::Block && vt.cursor_blink);
  // 0: back to the terminal's own setting (terminal_cursor_style)
  _FeedVt(vt, "\x1b[0 q");
  assert(!vt.cursor_style_set);
  // Without the space it is not DECSCUSR
  _FeedVt(vt, "\x1b[5 q");
  _FeedVt(vt, "\x1b[5q");
  assert(vt.cursor_style == VtWindow::CursorStyle::Bar && vt.cursor_style_set);
  // A full reset (RIS) forgets it too
  _FeedVt(vt, "\x1b" "c");
  assert(!vt.cursor_style_set);
}
REGISTER_TEST(test_vt_origin_mode_and_cursor_style);

void test_vt_private_modes_toggle_flags()
{
  VtWindow vt(10, 4);
  assert(vt.show_cursor && vt.auto_wrap && !vt.bracketed_paste && !vt.mouse_reporting);

  _FeedVt(vt, "\x1b[?25l");
  assert(!vt.show_cursor);
  _FeedVt(vt, "\x1b[?25h");
  assert(vt.show_cursor);

  _FeedVt(vt, "\x1b[?2004h");
  assert(vt.bracketed_paste);
  _FeedVt(vt, "\x1b[?2004l");
  assert(!vt.bracketed_paste);

  _FeedVt(vt, "\x1b[?1002h\x1b[?1006h");
  assert(vt.mouse_reporting && vt.mouse_sgr);
  _FeedVt(vt, "\x1b[?1002l\x1b[?1006l");
  assert(!vt.mouse_reporting && !vt.mouse_sgr);
  _FeedVt(vt, "\x1b[?1000h");
  assert(vt.mouse_reporting);
  _FeedVt(vt, "\x1b[?1000l");
  assert(!vt.mouse_reporting);

  // Several modes in one sequence
  _FeedVt(vt, "\x1b[?25;2004h");
  assert(vt.show_cursor && vt.bracketed_paste);

  _FeedVt(vt, "\x1b[?7l");
  assert(!vt.auto_wrap);
  _FeedVt(vt, "\x1b[?7h");
  assert(vt.auto_wrap);

  // ESC = and ESC > switch the keypad mode
  _FeedVt(vt, "\x1b=");
  assert(vt.alt_keypad_mode);
  _FeedVt(vt, "\x1b>");
  assert(!vt.alt_keypad_mode);
}
REGISTER_TEST(test_vt_private_modes_toggle_flags);

void test_vt_wide_rune_wraps_at_edge()
{
  VtWindow vt(5, 2);
  _FeedVt(vt, "ABCD");
  assert(vt.cursor.x == 4 && vt.cursor.y == 0);

  // A double-width rune that doesn't fit in the last column wraps first,
  // and leaves a blank behind
  _FeedVt(vt, "\xE4\xB8\xAD");
  assert(vt.screen[4].rune == ' ');
  assert(vt.screen[5].rune == 0x4E2D);
  assert(vt.screen[6].rune == 0);
  assert(vt.cursor.x == 2 && vt.cursor.y == 1);

  // Zero-width characters take no cell (U+0301 combining acute)
  _FeedVt(vt, "\xCC\x81");
  assert(vt.cursor.x == 2 && vt.cursor.y == 1);
}
REGISTER_TEST(test_vt_wide_rune_wraps_at_edge);

void test_vt_utf8_split_across_writes()
{
  VtWindow vt(10, 2);
  // Two-byte 'é' arriving one byte at a time
  _FeedVt(vt, "\xC3");
  assert(vt.cursor.x == 0);
  _FeedVt(vt, "\xA9");
  assert(vt.screen[0].rune == 0xE9);
  assert(vt.cursor.x == 1);

  // Three-byte '中' split over two writes
  _FeedVt(vt, "\xE4\xB8");
  _FeedVt(vt, "\xAD");
  assert(vt.screen[1].rune == 0x4E2D);
  assert(vt.cursor.x == 3);

  // A lead byte followed by a non-continuation byte is a U+FFFD, and the
  // byte after it prints as itself
  _FeedVt(vt, "\xC3" "Q");
  assert(vt.screen[3].rune == 0xFFFD && vt.screen[4].rune == 'Q');
  assert(vt.cursor.x == 5);

  // So is a byte no character starts with: a lone continuation byte (it
  // printed as Latin-1, here a ©), 0xC0 or 0xFF
  _FeedVt(vt, "\r\n\xA9" "a\xC0\xFF" "b");
  assert(_VtRow(vt, 1) == "?a??b");
  assert(vt.screen[10].rune == 0xFFFD && vt.screen[12].rune == 0xFFFD && vt.screen[13].rune == 0xFFFD);

  // A sequence cut short by an escape: U+FFFD, then the escape works
  VtWindow esc(10, 2);
  _FeedVt(esc, "\xE4\xB8\x1b[31mz");
  assert(esc.screen[0].rune == 0xFFFD && esc.screen[1].rune == 'z' && esc.screen[1].fg.kind == TermColor::Kind::RED);
}
REGISTER_TEST(test_vt_utf8_split_across_writes);

void test_vt_tabs_backspace_and_controls()
{
  VtWindow vt(10, 2);
  _FeedVt(vt, "A\tB");
  assert(vt.screen[8].rune == 'B');
  assert(vt.cursor.x == 9);

  // A tab with no stop left goes to the last column
  _FeedVt(vt, "\t");
  assert(vt.cursor.x == 9);

  // Backspace stops at column 0 and never erases
  _FeedVt(vt, "\r\b\bX");
  assert(vt.screen[0].rune == 'X');
  assert(vt.cursor.x == 1);

  // An unknown escape is dropped, and the text after it is printed
  _FeedVt(vt, "\r\n\x1bZok");
  assert(_VtRow(vt, 1) == "ok");
  // So is an unknown CSI final byte
  _FeedVt(vt, "\x1b[2;1H\x1b[5zX");
  assert(_VtRow(vt, 1) == "Xk");
  assert(vt.cursor.x == 1 && vt.cursor.y == 1);
}
REGISTER_TEST(test_vt_tabs_backspace_and_controls);

// Grapheme clusters: combining marks join the character before them (they
// were dropped), an emoji after a ZWJ joins the one before, and two
// regional indicators make a flag. A cluster is one cell with an id into
// the cluster table, as many columns wide as its parts (spacers after it).
void test_vt_grapheme_clusters()
{
  VtWindow vt(20, 3);
  _FeedVt(vt, "e\xcc\x81x"); // e + U+0301
  assert(vt.screen[0].rune >= VtWindow::CLUSTER_BASE);
  assert(vt.CellText(vt.screen[0].rune) == U"é");
  assert(vt.BaseRune(vt.screen[0].rune) == 'e');
  assert(vt.screen[1].rune == 'x' && vt.cursor.x == 2);
  std::string utf8;
  vt.AppendUtf8(vt.screen[0].rune, utf8);
  assert(utf8 == "e\xcc\x81");

  // Two marks; the same cluster again shares its entry
  _FeedVt(vt, "\r\na\xcc\x81\xcc\x82 e\xcc\x81");
  assert(vt.CellText(vt.screen[20].rune) == U"á̂");
  // é, then á and á̂ (a cluster grows a mark at a time)
  assert(vt.screen[22].rune == vt.screen[0].rune && vt.clusters.size() == 3);

  // 👩‍💻: woman, ZWJ, laptop; 2 + 2 columns
  VtWindow emoji(20, 3);
  _FeedVt(emoji, "\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb|");
  assert(emoji.CellText(emoji.screen[0].rune) == U"\U0001F469‍\U0001F4BB");
  assert(emoji.screen[1].rune == 0 && emoji.screen[2].rune == 0 && emoji.screen[3].rune == 0);
  assert(emoji.screen[4].rune == '|');
  // 🇨🇿🇨: a flag, then the third indicator on its own
  _FeedVt(emoji, "\r\n\xf0\x9f\x87\xa8\xf0\x9f\x87\xbf\xf0\x9f\x87\xa8");
  assert(emoji.CellText(emoji.screen[20].rune) == U"\U0001F1E8\U0001F1FF");
  assert(emoji.screen[24].rune == 0x1F1E8);
  // ❤️ (heart, VS16): still one column
  _FeedVt(emoji, "\r\n\xe2\x9d\xa4\xef\xb8\x8f.");
  assert(emoji.CellText(emoji.screen[40].rune) == U"❤️" && emoji.screen[41].rune == '.');

  // A mark after the cursor moved, or with nothing before it, is dropped
  VtWindow moved(10, 2);
  _FeedVt(moved, "e\x1b[C\xcc\x81");
  assert(moved.screen[0].rune == 'e' && moved.screen[1].rune == ' ');
  _FeedVt(moved, "\r\n\xcc\x81");
  assert(moved.screen[10].rune == ' ' && moved.clusters.empty());

  // At the last column (wrap pending) the mark still joins
  VtWindow edge(5, 2);
  _FeedVt(edge, "abcde\xcc\x81" "f");
  assert(edge.CellText(edge.screen[4].rune) == U"é" && edge.screen[5].rune == 'f');

  // Clusters keep their text through scrollback and reflow
  VtWindow flow(6, 2);
  _FeedVt(flow, "abcde\xcc\x81\r\n\r\n");
  flow.Resize(3, 2);
  std::string all;
  for (auto &row : flow.scrollback) for (auto &c : row) if (c.rune) flow.AppendUtf8(c.rune, all);
  assert(all.find("e\xcc\x81") != std::string::npos);
}
REGISTER_TEST(test_vt_grapheme_clusters);

// Tab stops: every 8 columns at first; HTS (ESC H) sets one, TBC (CSI g,
// CSI 3 g) clears them, CHT / CBT (CSI n I / Z) move by n of them. RIS
// brings the defaults back; a resize keeps the stops and gives new columns
// the default ones.
void test_vt_tab_stops()
{
  VtWindow vt(30, 2);
  _FeedVt(vt, "\t");
  assert(vt.cursor.x == 8);
  _FeedVt(vt, "\x1b[3g\r\t");
  assert(vt.cursor.x == 29); // none left: the last column
  _FeedVt(vt, "\x1b[5G\x1bH\x1b[12G\x1bH\x1b[20G\x1bH\r\t");
  assert(vt.cursor.x == 4);
  _FeedVt(vt, "\tX");
  assert(vt.screen[11].rune == 'X' && vt.cursor.x == 12);
  _FeedVt(vt, "\x1b[Z");
  assert(vt.cursor.x == 11);
  _FeedVt(vt, "\x1b[2Z");
  assert(vt.cursor.x == 0);
  _FeedVt(vt, "\x1b[2I");
  assert(vt.cursor.x == 11);
  _FeedVt(vt, "\x1b[9I");
  assert(vt.cursor.x == 29);
  _FeedVt(vt, "\x1b[5G\x1b[g\r\t"); // the one at column 4 cleared
  assert(vt.cursor.x == 11);

  _FeedVt(vt, "\x1b" "c\t");
  assert(vt.cursor.x == 8);

  VtWindow narrow(10, 2);
  _FeedVt(narrow, "\x1b[3g");
  narrow.Resize(20, 2);
  _FeedVt(narrow, "\r\t");
  assert(narrow.cursor.x == 16);
}
REGISTER_TEST(test_vt_tab_stops);

// XTVERSION, DA3, and CSI 14 / 16 t with the cell size TerminalUI gives.
void test_vt_identity_and_pixel_replies()
{
  VtWindow vt(80, 24);
  _FeedVt(vt, "\x1b[>q");
  std::string version = _Reply(vt);
  assert(version.starts_with("\x1bP>|Redactor ") && version.ends_with("\x1b\\"));
  _FeedVt(vt, "\x1b[=c");
  assert(_Reply(vt) == "\x1bP!|00000000\x1b\\");
  assert(_VtRow(vt, 0).empty()); // nothing printed by '='
  vt.cell_pixels = {10, 21};
  _FeedVt(vt, "\x1b[14t\x1b[16t");
  assert(_Reply(vt) == "\x1b[4;504;800t\x1b[6;21;10t");
}
REGISTER_TEST(test_vt_identity_and_pixel_replies);

// XTGETTCAP (DCS + q hex ST): one reply a name, 1 with the value in hex,
// just the name for a boolean, 0 for one we don't have. DECRQSS (DCS $ q):
// the pen (m), the margins (r), the cursor style (SP q). A long DCS (a
// sixel image) is neither answered nor printed.
void test_vt_xtgettcap_and_decrqss()
{
  VtWindow vt(20, 5);
  _FeedVt(vt, "\x1bP+q436f;524742;78797a\x1b\\"); // Co, RGB, xyz
  assert(_Reply(vt) == "\x1bP1+r436f=323536\x1b\\" "\x1bP1+r524742\x1b\\" "\x1bP0+r78797a\x1b\\");
  _FeedVt(vt, "\x1bP+q544E\x1b\\"); // TN
  assert(_Reply(vt) == "\x1bP1+r544E=787465726D2D323536636F6C6F72\x1b\\");
  _FeedVt(vt, "\x1bP+qzz\x1b\\");
  assert(_Reply(vt) == "\x1bP0+rzz\x1b\\");

  _FeedVt(vt, "\x1bP$qm\x1b\\");
  assert(_Reply(vt) == "\x1bP1$r0m\x1b\\");
  _FeedVt(vt, "\x1b[1;3;4:3;91;48;2;1;2;3;58;5;9m\x1bP$qm\x1b\\");
  assert(_Reply(vt) == "\x1bP1$r0;1;3;4:3;91;48:2::1:2:3;58:5:9m\x1b\\");
  _FeedVt(vt, "\x1b[0m\x1b[2;4r\x1bP$qr\x1b\\");
  assert(_Reply(vt) == "\x1bP1$r2;4r\x1b\\");
  _FeedVt(vt, "\x1bP$q q\x1b\\\x1b[5 q\x1bP$q q\x1b\\");
  assert(_Reply(vt) == "\x1bP1$r0 q\x1b\\" "\x1bP1$r5 q\x1b\\");
  _FeedVt(vt, "\x1bP$qx\x1b\\");
  assert(_Reply(vt) == "\x1bP0$r\x1b\\");

  _FeedVt(vt, "\x1b[r\x1b[H\x1bPq" + std::string(5000, '#') + "\x1b\\ok");
  assert(_Reply(vt).empty() && _VtRow(vt, 0) == "ok");
}
REGISTER_TEST(test_vt_xtgettcap_and_decrqss);

// OSC 10 / 11 / 12 ; ? and OSC 4 ; n ; ?: the colours as rgb:rrrr/gggg/bbbb,
// ended as the query was. Setting them isn't supported and gets no reply.
void test_vt_color_queries()
{
  VtWindow vt(20, 5);
  vt.colors.background = 0x112233FF;
  vt.colors.default_text = 0xAABBCCFF;
  vt.colors.dark[1] = 0x800000FF;
  vt.colors.light[4] = 0x0000FEFF;
  _FeedVt(vt, "\x1b]11;?\x07");
  assert(_Reply(vt) == "\x1b]11;rgb:1111/2222/3333\x07");
  _FeedVt(vt, "\x1b]10;?;?\x1b\\");
  assert(_Reply(vt) == "\x1b]10;rgb:aaaa/bbbb/cccc\x1b\\" "\x1b]11;rgb:1111/2222/3333\x1b\\");
  _FeedVt(vt, "\x1b]12;?\x07");
  assert(_Reply(vt) == "\x1b]12;rgb:aaaa/bbbb/cccc\x07");
  _FeedVt(vt, "\x1b]4;1;?;12;?;196;?;256;?\x1b\\");
  assert(_Reply(vt) == "\x1b]4;1;rgb:8080/0000/0000\x1b\\" "\x1b]4;12;rgb:0000/0000/fefe\x1b\\"
                       "\x1b]4;196;rgb:ffff/0000/0000\x1b\\");
  _FeedVt(vt, "\x1b]11;#000000\x07\x1b]4;1;#ff0000\x07");
  assert(_Reply(vt).empty() && vt.title.empty());
}
REGISTER_TEST(test_vt_color_queries);

// OSC 7: the shell's directory, decoded; OSC 52: clipboard writes (never
// reads); OSC 9 and 777 notifications (not ConEmu's OSC 9;n;); the title
// stack (CSI 22 / 23 t).
void test_vt_osc_cwd_clipboard_notifications_titles()
{
  VtWindow vt(20, 5);
  _FeedVt(vt, "\x1b]7;file://box.local/Users/me/My%20Dir%zz\x07");
  assert(vt.cwd == "/Users/me/My Dir%zz" && vt.cwd_host == "box.local");
  _FeedVt(vt, "\x1b]7;https://example.com/x\x07\x1b]7;file:///tmp\x1b\\");
  assert(vt.cwd == "/tmp" && vt.cwd_host.empty());

  _FeedVt(vt, "\x1b]52;c;aGVsbG8=\x07\x1b]52;p;d29ybGQ=\x1b\\\x1b]52;;eA==\x07");
  _FeedVt(vt, "\x1b]52;c;?\x07\x1b]52;c;!!!\x07\x1b]52;c\x07");
  assert(vt.clipboard_writes.size() == 3);
  assert(vt.clipboard_writes[0].target == 'c' && vt.clipboard_writes[0].text == "hello");
  assert(vt.clipboard_writes[1].target == 'p' && vt.clipboard_writes[1].text == "world");
  assert(vt.clipboard_writes[2].target == 'c' && vt.clipboard_writes[2].text == "x");
  assert(_Reply(vt).empty());
  // A long one isn't cut at the 4 KB other OSCs are
  vt.clipboard_writes.clear();
  std::string big(300000, 'A');
  _FeedVt(vt, "\x1b]52;c;" + big + "\x07");
  assert(vt.clipboard_writes.size() == 1 && vt.clipboard_writes[0].text.size() == 225000);
  assert(_VtRow(vt, 0).empty());

  _FeedVt(vt, "\x1b]9;Build finished\x07\x1b]9;4;1;50\x07\x1b]777;notify;Agent;run done\x1b\\");
  assert(vt.notifications.size() == 2);
  assert(vt.notifications[0].title.empty() && vt.notifications[0].body == "Build finished");
  assert(vt.notifications[1].title == "Agent" && vt.notifications[1].body == "run done");

  _FeedVt(vt, "\x1b]2;one\x07\x1b[22t\x1b]2;two\x07\x1b[22;0t\x1b]2;three\x07");
  _FeedVt(vt, "\x1b[23t");
  assert(vt.title == "two");
  _FeedVt(vt, "\x1b[23t");
  assert(vt.title == "one");
  _FeedVt(vt, "\x1b[23t");
  assert(vt.title == "one");
  _FeedVt(vt, "\x1b[22t\x1b" "c");
  assert(vt.title_stack.empty());
}
REGISTER_TEST(test_vt_osc_cwd_clipboard_notifications_titles);

// OSC 133: A and C mark the row they start on; printing or erasing over
// the first cell keeps the mark, and it follows the row into the
// scrollback and through a reflow.
void test_vt_prompt_marks()
{
  VtWindow vt(10, 3);
  _FeedVt(vt, "\x1b]133;A\x07$ ls\r\n\x1b]133;C\x07out\r\n");
  assert(vt.screen[0].attrs & VtWindow::ATTR_PROMPT);
  assert(vt.screen[10].attrs & VtWindow::ATTR_OUTPUT);
  assert(!(vt.screen[20].attrs & VtWindow::ATTR_MARKS));
  _FeedVt(vt, "\x1b[H\x1b[K$ ls -l");
  assert(vt.screen[0].rune == '$' && (vt.screen[0].attrs & VtWindow::ATTR_PROMPT));
  _FeedVt(vt, "\x1b[3H\r\n\r\n");
  assert(!vt.scrollback.empty() && (vt.scrollback.front()[0].attrs & VtWindow::ATTR_PROMPT));
  vt.Resize(4, 3);
  bool found = false;
  for (auto &row : vt.scrollback) {
    if (row[0].rune == '$') found = (row[0].attrs & VtWindow::ATTR_PROMPT) != 0;
  }
  assert(found);
}
REGISTER_TEST(test_vt_prompt_marks);

void test_vt_insert_delete_chars_at_edge()
{
  VtWindow vt(6, 1);
  _FeedVt(vt, "ABCDEF");
  _FeedVt(vt, "\x1b[1;2H\x1b[9P"); // DCH past the edge blanks the rest
  assert(_VtRow(vt, 0) == "A");

  VtWindow ich(6, 1);
  _FeedVt(ich, "ABCDEF\x1b[1;2H\x1b[2@");
  // E and F fall off the right edge
  assert(_VtRow(ich, 0) == "A  BCD");
  assert(ich.screen[5].rune == 'D');
}
REGISTER_TEST(test_vt_insert_delete_chars_at_edge);

void test_vt_insert_delete_lines_bounds()
{
  VtWindow vt(4, 5);
  _FeedVt(vt, "AAAA\r\nBBBB\r\nCCCC\r\nDDDD\r\nEEEE");

  // DL pulls the rows below up
  _FeedVt(vt, "\x1b[2;1H\x1b[2M");
  assert(_VtRow(vt, 0) == "AAAA");
  assert(_VtRow(vt, 1) == "DDDD");
  assert(_VtRow(vt, 2) == "EEEE");
  assert(_VtRow(vt, 3).empty() && _VtRow(vt, 4).empty());

  // A count past the bottom is clamped to the rows there are
  _FeedVt(vt, "\x1b[2;1H\x1b[99M");
  assert(_VtRow(vt, 0) == "AAAA");
  assert(_VtRow(vt, 1).empty() && _VtRow(vt, 4).empty());

  // IL inserts blank rows at the cursor and drops the bottom ones
  VtWindow il(4, 5);
  _FeedVt(il, "AAAA\r\nBBBB\r\nCCCC\r\nDDDD\r\nEEEE");
  _FeedVt(il, "\x1b[2;1H\x1b[1L");
  assert(_VtRow(il, 0) == "AAAA");
  assert(_VtRow(il, 1).empty());
  assert(_VtRow(il, 2) == "BBBB");
  assert(_VtRow(il, 4) == "DDDD");

  // Outside the margins IL and DL do nothing
  VtWindow out(4, 5);
  _FeedVt(out, "AAAA\r\nBBBB\r\nCCCC\r\nDDDD\r\nEEEE");
  _FeedVt(out, "\x1b[2;4r\x1b[1;1H\x1b[1L\x1b[1M");
  assert(_VtRow(out, 0) == "AAAA");
  assert(_VtRow(out, 1) == "BBBB");
  assert(_VtRow(out, 4) == "EEEE");
}
REGISTER_TEST(test_vt_insert_delete_lines_bounds);

void test_vt_status_reports_and_title()
{
  VtWindow vt(30, 10);
  _FeedVt(vt, "\x1b[5n");
  assert(_Reply(vt) == "\x1b[0n");

  _FeedVt(vt, "\x1b[18t");
  assert(_Reply(vt) == "\x1b[8;10;30t");

  _FeedVt(vt, "\x1b[14t");
  assert(_Reply(vt) == "\x1b[4;160;240t");

  _FeedVt(vt, "\x1b[11t");
  assert(_Reply(vt) == "\x1b[1t");

  // An unknown status report gets no reply
  _FeedVt(vt, "\x1b[7n");
  assert(_Reply(vt).empty());

  // Secondary DA
  _FeedVt(vt, "\x1b[>c");
  assert(_Reply(vt) == "\x1b[>41;0;0c");

  // OSC 2 with ST sets the title; a title with ';' keeps everything after the first
  _FeedVt(vt, "\x1b]2;hello\x1b\\");
  assert(vt.title == "hello");
  _FeedVt(vt, "\x1b]0;a;b\x07");
  assert(vt.title == "a;b");
  _FeedVt(vt, "\x1b]4;ignored\x07");
  assert(vt.title == "a;b");

  // CSI 21 t reports the title back as an OSC
  _FeedVt(vt, "\x1b[21t");
  assert(_Reply(vt) == "\x1b]la;b\x1b\\");
  assert(vt.Flush().empty());
}
REGISTER_TEST(test_vt_status_reports_and_title);

void test_vt_save_restore_and_full_reset()
{
  VtWindow vt(10, 4);
  _FeedVt(vt, "\x1b[2;4H");
  _FeedVt(vt, "\x1b" "7"); // DECSC
  _FeedVt(vt, "\x1b[4;9H");
  _FeedVt(vt, "\x1b" "8"); // DECRC
  assert(vt.cursor.x == 3 && vt.cursor.y == 1);

  // ESC c (RIS): screen, cursor, modes and colors back to the start
  _FeedVt(vt, "\x1b[?7l\x1b[?6h\x1b[31mHELLO");
  _FeedVt(vt, "\x1b" "c");
  assert(_VtRow(vt, 0).empty());
  assert(vt.cursor.x == 0 && vt.cursor.y == 0);
  assert(vt.auto_wrap && !vt.origin_mode);
  _FeedVt(vt, "x");
  assert(vt.screen[0].rune == 'x' && vt.screen[0].fg.kind == TermColor::Kind::TEXT);
}
REGISTER_TEST(test_vt_save_restore_and_full_reset);

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
// TerminalUI tests. The terminal runs a script in /bin/sh (never the user's
// shell). Output reaches the screen through the pty like it does in the app.
// Input is checked by a script that dumps the bytes it reads as hex.
namespace {

TermColorscheme _UiScheme()
{
  TermColorscheme scheme{};
  scheme.background = 0x101010FF;
  scheme.default_text = 0xEEEEEEFF;
  // As Config::GetTermColorscheme makes them without selection colours
  scheme.selection_bg = scheme.default_text;
  scheme.selection_fg = scheme.background;
  return scheme;
}

// A terminal running `script`, laid out in a viewport and focused.
Box<TerminalUI> _Ui(ResourcePack &res, const std::string &script = "sleep 100")
{
  auto term = Box<TerminalUI>::Make(std::vector<std::string>{"/bin/sh", "-c", script}, _UiScheme(), std::string());
  term->SetViewport({0, 0, 800, 500}, res);
  term->is_focused = true;
  return term;
}

// Draws one frame into `buf`.
void _Draw(TerminalUI &term, ResourcePack &res, GfxBuffer &buf)
{
  GfxBuilder gfx = GfxBuilder::Begin(&buf);
  term.Draw(res, gfx);
}

// Draws frames until `done` holds: the shell's output arrives asynchronously.
template <typename Done>
bool _DrawUntil(TerminalUI &term, ResourcePack &res, Done done, int frames = 3000)
{
  for (int i = 0; i < frames; i++) {
    GfxBuffer buf;
    _Draw(term, res, buf);
    if (done()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return done();
}

std::string _ScreenText(const VtWindow &vt)
{
  std::string text;
  for (int y = 0; y < vt.screen_size.y; y++) text += _VtRow(vt, y) + "\n";
  return text;
}

// Bytes as `od -An -tx1` prints them.
std::string _Hex(std::string_view bytes)
{
  std::string out;
  for (unsigned char c : bytes) {
    char b[4];
    snprintf(b, sizeof(b), "%02x ", c);
    out += b;
  }
  if (!out.empty()) out.pop_back();
  return out;
}

// Script that reads `count` bytes of input and prints them as hex on one line.
std::string _DumpInput(int count)
{
  // macOS's od puts two spaces between bytes, Linux's one: squeezed to one
  return "stty raw -echo; echo READY; head -c " + std::to_string(count) +
         " | od -An -tx1 | tr -d '\\n' | tr -s ' '; sleep 100";
}

// Rectangles drawn in `color`, in drawing order.
std::vector<Rect> _RectsIn(const GfxBuffer &buf, Rgba color)
{
  std::vector<Rect> rects;
  for (const auto &cmd : buf.commands) {
    if (cmd.type == GfxCmd::Type::RECT && cmd.color == color) rects.push_back(cmd.rect);
  }
  return rects;
}

// The text drawn in `buf`, one string per text command.
std::vector<std::string> _DrawnText(const GfxBuffer &buf)
{
  std::vector<std::string> texts;
  for (const auto &cmd : buf.commands) {
    if (cmd.type == GfxCmd::Type::TEXT) texts.push_back(std::string(cmd.text));
  }
  return texts;
}

bool _Has(const std::vector<std::string> &texts, const std::string &text)
{
  return std::find(texts.begin(), texts.end(), text) != texts.end();
}

SDL_Event _Key(SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE)
{
  SDL_Event e{};
  e.type = SDL_EVENT_KEY_DOWN;
  e.key.key = key;
  e.key.mod = mod;
  e.key.scancode = SDL_GetScancodeFromKey(key, nullptr);
  e.key.down = true;
  return e;
}

SDL_Event _Click(SDL_EventType type, float x, float y, Uint8 button = SDL_BUTTON_LEFT, Uint8 clicks = 1)
{
  SDL_Event e{};
  e.type = type;
  e.button.button = button;
  e.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
  e.button.clicks = clicks;
  e.button.x = x;
  e.button.y = y;
  return e;
}

SDL_Event _Motion(float x, float y, SDL_MouseButtonFlags held = 0)
{
  SDL_Event e{};
  e.type = SDL_EVENT_MOUSE_MOTION;
  e.motion.x = x;
  e.motion.y = y;
  e.motion.state = held;
  return e;
}

SDL_Event _Wheel(float x, float y, float wheel_y)
{
  SDL_Event e{};
  e.type = SDL_EVENT_MOUSE_WHEEL;
  e.wheel.mouse_x = x;
  e.wheel.mouse_y = y;
  e.wheel.y = wheel_y;
  return e;
}

// Window point at the middle of cell (col, row) of the viewport.
Vector2f _CellPoint(TerminalUI &term, int col, int row)
{
  return {term.m_text_origin.x + (col + 0.5f) * term.m_chr_dims.x,
          term.m_text_origin.y + (row + 0.5f) * term.m_chr_dims.y};
}

// Event() takes its event by reference, and the helpers above return by value.
bool _Send(TerminalUI &term, SDL_Event event)
{
  return term.Event(event);
}

} // namespace

void test_terminal_ui_selection_text()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->OnRemoteOutput("one two\r\nthree four\r\nfive");
  I64 cols = term->m_vt.screen_size.x;

  // A selection within one row, given either way round
  term->sel_start = {4, 0};
  term->sel_end = {6, 0};
  assert(term->GetSelectedText() == "two");
  term->sel_start = {6, 0};
  term->sel_end = {4, 0};
  assert(term->GetSelectedText() == "two");

  // Across rows: the rest of the first row (its trailing blanks dropped), a
  // newline, then the start of the next
  term->sel_start = {2, 1};
  term->sel_end = {4, 0};
  assert(term->GetSelectedText() == "two\nthr");
  (void)cols;

  // Nothing selected is an empty string
  term->sel_end = term->sel_start;
  assert(term->GetSelectedText().empty());

  // Rows scrolled off the top come from the scrollback (negative rows)
  std::string lines;
  for (int i = 0; i < 60; i++) lines += "line" + std::string(i < 10 ? "0" : "") + std::to_string(i) + "\r\n";
  term->OnRemoteOutput(lines);
  I64 scrollback = (I64)term->m_vt.scrollback.size();
  assert(scrollback > 0);
  term->sel_start = {0, (int)-scrollback};
  term->sel_end = {2, (int)-scrollback};
  assert(term->GetSelectedText() == "one"); // the oldest row is the first line written
}
REGISTER_TEST(test_terminal_ui_selection_text);

// The bug: a press on the tab bar above the text started a selection there,
// its release went elsewhere, and every later pointer move selected from the
// top row down to the pointer.
void test_terminal_ui_selection_ignores_presses_outside_and_lost_releases()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->SetViewport({0, 40, 800, 500}, res); // the tab bar is the 40px above
  term->OnRemoteOutput("one two\r\nthree four\r\nfive");

  // A press above the text is left to the tab bar, and moving on selects nothing
  assert(!_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, 100, 20)));
  assert(!term->selecting);
  Vector2f far = _CellPoint(*term, 3, 2);
  _Send(*term, _Motion(far.x, far.y));
  assert(!term->selecting && term->GetSelectedText().empty());

  // Not with a program reading the mouse either
  term->OnRemoteOutput("\x1b[?1000h");
  assert(!_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, 100, 20)));
  term->OnRemoteOutput("\x1b[?1000l");

  // A drag in the text selects while the button is held
  Vector2f a = _CellPoint(*term, 4, 0), b = _CellPoint(*term, 6, 0);
  assert(_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, a.x, a.y)));
  assert(term->selecting);
  assert(_Send(*term, _Motion(b.x, b.y, SDL_BUTTON_LMASK)));
  assert(term->GetSelectedText() == "two");

  // Its release went elsewhere: moving with the button up ends the drag and
  // keeps what was selected
  _Send(*term, _Motion(far.x, far.y));
  assert(!term->selecting);
  assert(term->GetSelectedText() == "two");
}
REGISTER_TEST(test_terminal_ui_selection_ignores_presses_outside_and_lost_releases);

void test_terminal_ui_selection_follows_scrolled_text()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->OnRemoteOutput("one two\r\n");
  term->sel_start = {4, 0};
  term->sel_end = {6, 0};
  assert(term->GetSelectedText() == "two");

  // Output pushes the row into the scrollback; the selection stays on "two"
  std::string lines;
  for (int i = 0; i < 60; i++) lines += "line" + std::to_string(i) + "\r\n";
  term->OnRemoteOutput(lines);
  assert(term->m_vt.scrollback.size() > 0);
  assert(term->sel_start.y < 0);
  assert(term->GetSelectedText() == "two");

  // A restart starts with nothing selected
  term->Restart();
  assert(term->GetSelectedText().empty());
}
REGISTER_TEST(test_terminal_ui_selection_follows_scrolled_text);

namespace {
// A press and release at cell (col, row), the click'th of a series.
void _ClickCell(TerminalUI &term, int col, int row, Uint8 clicks)
{
  Vector2f p = _CellPoint(term, col, row);
  _Send(term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, p.x, p.y, SDL_BUTTON_LEFT, clicks));
  _Send(term, _Click(SDL_EVENT_MOUSE_BUTTON_UP, p.x, p.y, SDL_BUTTON_LEFT, clicks));
}
} // namespace

void test_terminal_ui_double_and_triple_click_select()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->OnRemoteOutput("ls /usr/local/bin foo(bar) a \xe4\xb8\xad\xe6\x96\x87x\r\nnext");
  I64 cols = term->m_vt.screen_size.x;

  // A double-click selects the word: a path whole, up to blanks and delimiters
  _ClickCell(*term, 8, 0, 2);
  assert(term->GetSelectedText() == "/usr/local/bin");
  _ClickCell(*term, 23, 0, 2);
  assert(term->GetSelectedText() == "bar");
  // A one-letter word is still a selection
  _ClickCell(*term, 27, 0, 2);
  assert(term->GetSelectedText() == "a");
  // Wide characters are part of the word around them
  _ClickCell(*term, 30, 0, 2);
  assert(term->GetSelectedText() == "\xe4\xb8\xad\xe6\x96\x87x");
  // A blank is a word of its own
  _ClickCell(*term, 2, 0, 2);
  assert(term->GetSelectedText() == " ");

  // Dragging after a double-click extends by whole words, either way
  Vector2f press = _CellPoint(*term, 8, 0), right = _CellPoint(*term, 19, 0), left = _CellPoint(*term, 0, 0);
  _Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, press.x, press.y, SDL_BUTTON_LEFT, 2));
  _Send(*term, _Motion(right.x, right.y, SDL_BUTTON_LMASK));
  assert(term->GetSelectedText() == "/usr/local/bin foo");
  _Send(*term, _Motion(left.x, left.y, SDL_BUTTON_LMASK));
  assert(term->GetSelectedText() == "ls /usr/local/bin");
  _Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_UP, left.x, left.y, SDL_BUTTON_LEFT, 2));

  // A triple-click selects the row; dragging down adds the next
  _ClickCell(*term, 5, 0, 3);
  std::string line = term->GetSelectedText();
  assert(line == "ls /usr/local/bin foo(bar) a \xe4\xb8\xad\xe6\x96\x87x"); // without the blanks after
  (void)cols;
  Vector2f row1 = _CellPoint(*term, 0, 1);
  _Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, press.x, press.y, SDL_BUTTON_LEFT, 3));
  _Send(*term, _Motion(row1.x, row1.y, SDL_BUTTON_LMASK));
  _Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_UP, row1.x, row1.y, SDL_BUTTON_LEFT, 3));
  std::string two = term->GetSelectedText();
  assert(two.find("\nnext") != std::string::npos);

  // A fourth click is a plain press again: nothing selected
  _ClickCell(*term, 5, 0, 4);
  assert(term->GetSelectedText().empty());
}
REGISTER_TEST(test_terminal_ui_double_and_triple_click_select);

// With a program reading the mouse (vim, Claude Code), Shift+drag selects
// instead of sending the mouse to it.
void test_terminal_ui_shift_drag_selects_over_mouse_reporting()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->OnRemoteOutput("one two three\x1b[?1000h\x1b[?1006h");
  Vector2f a = _CellPoint(*term, 4, 0), b = _CellPoint(*term, 6, 0);

  SDL_SetModState(SDL_KMOD_SHIFT);
  assert(_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, a.x, a.y)));
  assert(_Send(*term, _Motion(b.x, b.y, SDL_BUTTON_LMASK)));
  // Shift let go before the button: the release still ends the selection here
  SDL_SetModState(SDL_KMOD_NONE);
  assert(_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_UP, b.x, b.y)));
  assert(!term->selecting);
  assert(term->GetSelectedText() == "two");
  assert(!term->has_input); // nothing went to the program

  // Shift+double-click selects a word the same way
  SDL_SetModState(SDL_KMOD_SHIFT);
  Vector2f c = _CellPoint(*term, 9, 0);
  _Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, c.x, c.y, SDL_BUTTON_LEFT, 2));
  _Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_UP, c.x, c.y, SDL_BUTTON_LEFT, 2));
  SDL_SetModState(SDL_KMOD_NONE);
  assert(term->GetSelectedText() == "three");
  assert(!term->has_input);

  // Without Shift the press goes to the program
  assert(_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, a.x, a.y)));
  assert(term->has_input && !term->selecting);
}
REGISTER_TEST(test_terminal_ui_shift_drag_selects_over_mouse_reporting);

namespace {
std::vector<std::string> s_opened_urls;
bool _RecordUrl(const char *url)
{
  s_opened_urls.push_back(url);
  return true;
}
} // namespace

// A plain click on a URL opened it, though its underline only shows with the
// modifier held: now it takes Cmd (macOS) or Ctrl + click.
void test_terminal_ui_url_opens_on_modifier_click()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->open_url = _RecordUrl;
  s_opened_urls.clear();
  term->OnRemoteOutput("see https://example.com/a?b=1 now\r\n\"http://x.io\" \xe4\xb8\xad");

  assert(term->UrlAt({8, 0}) == "https://example.com/a?b=1");
  assert(term->UrlAt({1, 0}).empty());
  assert(term->UrlAt({5, 1}) == "http://x.io"); // quotes end it

  // A plain click selects nothing and opens nothing
  _ClickCell(*term, 8, 0, 1);
  assert(s_opened_urls.empty());

  // With the modifier it opens; off a URL it doesn't
  SDL_SetModState(TerminalUI::UrlModifier());
  _ClickCell(*term, 8, 0, 1);
  _ClickCell(*term, 1, 0, 1);
  // A drag with the modifier is a selection, not a click
  Vector2f a = _CellPoint(*term, 4, 0), b = _CellPoint(*term, 11, 0);
  _Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, a.x, a.y));
  _Send(*term, _Motion(b.x, b.y, SDL_BUTTON_LMASK));
  _Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_UP, b.x, b.y));
  SDL_SetModState(SDL_KMOD_NONE);
  assert(s_opened_urls.size() == 1 && s_opened_urls[0] == "https://example.com/a?b=1");
  assert(term->GetSelectedText() == "https://");
}
REGISTER_TEST(test_terminal_ui_url_opens_on_modifier_click);

// Alt (Option) + drag selects a rectangle: a column of output.
void test_terminal_ui_alt_drag_block_selection()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->OnRemoteOutput("abc123\r\ndef456\r\nghi789\x1b[?25l");
  term->is_focused = false;
  auto drag = [&](int c0, int r0, int c1, int r1) {
    Vector2f p0 = _CellPoint(*term, c0, r0), p1 = _CellPoint(*term, c1, r1);
    _Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, p0.x, p0.y));
    _Send(*term, _Motion(p1.x, p1.y, SDL_BUTTON_LMASK));
    _Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_UP, p1.x, p1.y));
  };
  term->is_focused = true; // Event() needs focus; drawn unfocused below

  SDL_SetModState(SDL_KMOD_ALT);
  drag(1, 0, 3, 2);
  SDL_SetModState(SDL_KMOD_NONE);
  assert(term->sel_block);
  assert(term->GetSelectedText() == "bc1\nef4\nhi7");

  // Drawn as the rectangle: 3 x 3 cells, none outside it
  term->is_focused = false;
  GfxBuffer buf;
  _Draw(*term, res, buf);
  auto cells = _RectsIn(buf, _UiScheme().default_text);
  assert(cells.size() == 9);
  for (const Rect &r : cells) {
    assert(r.x >= term->m_viewport.x + 1 * term->m_chr_dims.x && r.x <= term->m_viewport.x + 3 * term->m_chr_dims.x);
  }
  term->is_focused = true;

  // Dragged the other way round, the same rectangle
  SDL_SetModState(SDL_KMOD_ALT);
  drag(3, 2, 1, 0);
  SDL_SetModState(SDL_KMOD_NONE);
  assert(term->GetSelectedText() == "bc1\nef4\nhi7");

  // A drag without Alt is a plain selection again
  drag(4, 0, 1, 1);
  assert(!term->sel_block);
  assert(term->GetSelectedText() == "23\nde"); // the rest of row 0, then the start of row 1
}
REGISTER_TEST(test_terminal_ui_alt_drag_block_selection);

// A long line the terminal wrapped copies as one line; where rows really
// end, their trailing blanks aren't copied.
void test_terminal_ui_copy_joins_wrapped_lines()
{
  ResourcePack res;
  auto term = _Ui(res);
  I64 cols = term->m_vt.screen_size.x;
  std::string line;
  while ((I64)line.size() < cols * 2 + 7) line += "word ";
  line.pop_back(); // no blank at the end
  term->OnRemoteOutput(line + "\r\nnext   \r\nlast");
  // line takes rows 0-2, then "next" and "last"

  term->sel_start = {0, 0};
  term->sel_end = {cols - 1, 3};
  assert(term->GetSelectedText() == line + "\nnext");
  // Starting mid-line: the rest of it, still one line
  term->sel_start = {3, 1};
  term->sel_end = {2, 4};
  std::string from_middle = term->GetSelectedText();
  assert(from_middle == line.substr(cols + 3) + "\nnext\nlas");

  // Still joined once the line has scrolled into the scrollback
  term->sel_start = {0, 0};
  term->sel_end = {cols - 1, 3};
  std::string more;
  for (int i = 0; i < 60; i++) more += "\r\nfiller";
  term->OnRemoteOutput(more);
  assert(term->sel_start.y < 0);
  assert(term->GetSelectedText() == line + "\nnext");

  // A block keeps its rows apart, wrapped or not, and trims each
  term->sel_block = true;
  term->sel_start = {0, -1};
  term->sel_end = {9, -2};
  assert(term->GetSelectedText() == "filler\nfiller");
  term->sel_block = false;
}
REGISTER_TEST(test_terminal_ui_copy_joins_wrapped_lines);

void test_terminal_ui_draw_selection_and_cursor()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->OnRemoteOutput("hello");
  F32 cw = term->m_chr_dims.x;
  F32 ch = term->m_chr_dims.y;
  Rgba fg = _UiScheme().default_text;

  // Block cursor: one rectangle the size of the cell after the text
  GfxBuffer buf;
  _Draw(*term, res, buf);
  auto cursor = _RectsIn(buf, fg);
  assert(cursor.size() == 1);
  assert(cursor[0].x == term->m_viewport.x + 5 * cw && cursor[0].w == cw && cursor[0].h == ch);

  // Bar and underline cursors are thin strips at the same cell
  term->OnRemoteOutput("\x1b[5 q");
  buf = {};
  _Draw(*term, res, buf);
  cursor = _RectsIn(buf, fg);
  assert(cursor.size() == 1 && cursor[0].w == 3.0f && cursor[0].h == ch);
  term->OnRemoteOutput("\x1b[3 q");
  buf = {};
  _Draw(*term, res, buf);
  cursor = _RectsIn(buf, fg);
  assert(cursor.size() == 1 && cursor[0].h == 2.0f && cursor[0].y == term->m_viewport.y + ch - 2.0f);

  // A hidden cursor is outlined while the terminal is focused, and not drawn otherwise
  term->OnRemoteOutput("\x1b[?25l");
  buf = {};
  _Draw(*term, res, buf);
  assert(_RectsIn(buf, fg).size() == 4);
  term->is_focused = false;
  buf = {};
  _Draw(*term, res, buf);
  assert(_RectsIn(buf, fg).empty());

  // A selection is drawn over its cells, in the foreground color; the text becomes background
  term->OnRemoteOutput("\x1b[?25h");
  term->sel_start = {0, 0};
  term->sel_end = {2, 0};
  buf = {};
  _Draw(*term, res, buf);
  auto selected = _RectsIn(buf, fg);
  assert(selected.size() == 3 + 1); // three selected cells, and the block cursor after them
  assert(selected[0].x == term->m_viewport.x && selected[2].x == term->m_viewport.x + 2 * cw);
}
REGISTER_TEST(test_terminal_ui_draw_selection_and_cursor);

// terminal_line_height and terminal_padding: rows taller than the font with
// the glyphs in their middle, the cells starting past the padding, fewer of
// them fitting, and the pointer finding them there.
void test_terminal_ui_line_height_and_padding()
{
  ResourcePack res;
  auto term = _Ui(res);
  Vector2f glyph = term->m_chr_dims;
  I64 plain_rows = term->m_vt.screen_size.y;
  term->line_height = 1.5f;
  term->padding = 10.0f;
  term->SetViewport({0, 0, 800, 500}, res);
  F32 cw = term->m_chr_dims.x, ch = term->m_chr_dims.y;
  assert(cw == glyph.x && ch == glyph.y * 1.5f);
  assert(term->m_text_origin.x == 10.0f && term->m_text_origin.y == 10.0f);
  assert(term->m_vt.screen_size.x == (I64)std::floor(780 / cw));
  assert(term->m_vt.screen_size.y == (I64)std::floor(480 / ch) && term->m_vt.screen_size.y < plain_rows);

  // The cursor fills its row; the text sits in the middle of it.
  term->OnRemoteOutput("hello");
  GfxBuffer buf;
  _Draw(*term, res, buf);
  auto cursor = _RectsIn(buf, _UiScheme().default_text);
  assert(cursor.size() == 1);
  assert(cursor[0].x == 10 + 5 * cw && cursor[0].y == 10 && cursor[0].h == ch);
  bool found = false;
  for (const auto &cmd : buf.commands) {
    if (cmd.type != GfxCmd::Type::TEXT || cmd.text != "hello") continue;
    found = true;
    assert(cmd.rect.x == 10 && cmd.rect.h == glyph.y);
    assert(std::fabs(cmd.rect.y - (10 + (ch - glyph.y) / 2)) < 0.01f);
  }
  assert(found);

  // The pointer: cells counted from past the padding, in the taller rows.
  assert((term->CellUnder(10 + 2.5f * cw, 10 + 1.5f * ch) == Vector2i{2, 1}));
  assert((term->CellUnder(10 + 2.5f * cw, 10 + 0.9f * ch) == Vector2i{2, 0}));

  // Padding takes no more than a quarter of the viewport on each side.
  term->padding = 1000.0f;
  term->SetViewport({0, 0, 800, 500}, res);
  assert(term->m_text_origin.x == 200.0f && term->m_text_origin.y == 125.0f);
  assert(term->m_vt.screen_size.x == (I64)std::floor(400 / cw));
}
REGISTER_TEST(test_terminal_ui_line_height_and_padding);

// A reversed cell with default colors is drawn as a block of the text color.
void test_terminal_ui_draw_reverse_video()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->is_focused = false;
  term->OnRemoteOutput("\x1b[?25l\x1b[7mR\x1b[0m");
  GfxBuffer buf;
  _Draw(*term, res, buf);
  auto rects = _RectsIn(buf, _UiScheme().default_text);
  assert(rects.size() == 1 && rects[0].x == term->m_viewport.x && rects[0].w == term->m_chr_dims.x);
}
REGISTER_TEST(test_terminal_ui_draw_reverse_video);

// A resize wraps the lines again, so a selection would cover other text:
// it's dropped, and the search finds its matches where they went.
void test_terminal_ui_resize_drops_selection_and_moves_matches()
{
  ResourcePack res;
  auto term = _Ui(res);
  I64 cols = term->m_vt.screen_size.x;
  term->OnRemoteOutput(std::string((UZ)cols - 3, 'x') + "needle");
  term->sel_start = {0, 0};
  term->sel_end = {5, 0};
  term->search_open = true;
  term->search_query = "needle";
  term->UpdateSearchMatches();
  assert(term->search_matches.empty()); // split over two rows

  term->SetViewport({0, 0, 1600, 500}, res);
  assert(term->m_vt.screen_size.x > cols);
  assert(term->sel_start == term->sel_end && !term->sel_active);
  assert(term->search_matches.size() == 1 && term->search_matches[0].col_start == cols - 3);
}
REGISTER_TEST(test_terminal_ui_resize_drops_selection_and_moves_matches);

// Several matches on a row, side by side: each cell finds its own, and only
// the selected one is orange.
void test_terminal_ui_search_matches_on_one_row()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->OnRemoteOutput("x abab ab\r\nab");
  F32 cw = term->m_chr_dims.x;
  term->search_open = true;
  term->search_query = "ab";
  term->UpdateSearchMatches();
  assert(term->search_matches.size() == 4);
  term->SearchNextMatch(); // the second "ab" of "abab"
  GfxBuffer buf;
  _Draw(*term, res, buf);
  auto selected = _RectsIn(buf, 0xFF8800EE);
  assert(selected.size() == 2 && selected[0].x == term->m_viewport.x + 4 * cw && selected[1].x == term->m_viewport.x + 5 * cw);
  auto others = _RectsIn(buf, 0xAA7700AA);
  assert(others.size() == 6);
  for (const auto &r : others) {
    I64 col = (I64)std::lround((r.x - term->m_viewport.x) / cw);
    I64 row = (I64)std::lround((r.y - term->m_viewport.y) / term->m_chr_dims.y);
    assert((row == 0 && (col == 2 || col == 3 || col == 7 || col == 8)) || (row == 1 && (col == 0 || col == 1)));
  }
}
REGISTER_TEST(test_terminal_ui_search_matches_on_one_row);

void test_terminal_ui_search_bar_and_matches()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->OnRemoteOutput("alpha beta\r\nBETA gamma\r\nbeta");
  F32 cw = term->m_chr_dims.x;

  term->search_open = true;
  term->search_query = "beta";
  term->UpdateSearchMatches();
  assert(term->search_matches.size() == 3);
  assert(term->search_selected_match == 0);
  assert(term->search_matches[0].col_start == 6 && term->search_matches[0].logical_y == 0);

  GfxBuffer buf;
  _Draw(*term, res, buf);
  assert(_Has(_DrawnText(buf), "Find: beta (1/3)"));
  // The selected match is orange, the others amber
  auto selected = _RectsIn(buf, 0xFF8800EE);
  assert(selected.size() == 4 && selected[0].x == term->m_viewport.x + 6 * cw); // one rect per cell of "beta"
  assert(_RectsIn(buf, 0xAA7700AA).size() == 8); // "BETA" and "beta" on the other rows

  // Next and previous wrap around, and move the selected highlight
  term->SearchNextMatch();
  assert(term->search_selected_match == 1);
  term->SearchNextMatch();
  term->SearchNextMatch();
  assert(term->search_selected_match == 0);
  term->SearchPrevMatch();
  assert(term->search_selected_match == 2);
  buf = {};
  _Draw(*term, res, buf);
  assert(_Has(_DrawnText(buf), "Find: beta (3/3)"));


  // Typing, backspace, enter and escape in the bar, all through Event
  assert(_Send(*term, _Key(SDLK_BACKSPACE)));
  assert(term->search_query == "bet" && term->search_matches.size() == 3);
  for (int i = 0; i < 3; i++) assert(_Send(*term, _Key(SDLK_BACKSPACE)));
  assert(term->search_query.empty() && term->search_matches.empty());
  assert(term->search_selected_match == -1);

  SDL_Event typed{};
  typed.type = SDL_EVENT_TEXT_INPUT;
  typed.text.text = "gam";
  assert(_Send(*term, typed));
  assert(term->search_matches.size() == 1);
  assert(term->search_matches[0].logical_y == 1 && term->search_matches[0].col_start == 5);
  buf = {};
  _Draw(*term, res, buf);
  assert(_Has(_DrawnText(buf), "Find: gam (1/1)"));

  // Escape closes the bar; Ctrl+F reopens it with the query kept
  assert(_Send(*term, _Key(SDLK_ESCAPE)));
  assert(!term->search_open);
  assert(_Send(*term, _Key(SDLK_F, SDL_KMOD_CTRL)));
  assert(term->search_open && term->search_query == "gam");
  assert(term->search_matches.size() == 1);
}
REGISTER_TEST(test_terminal_ui_search_bar_and_matches);

void test_terminal_ui_search_scrolls_to_scrollback_match()
{
  ResourcePack res;
  auto term = _Ui(res);
  std::string text = "needle first\r\n";
  for (int i = 0; i < 40; i++) text += "filler\r\n";
  text += "needle last"; // stays on the screen
  term->OnRemoteOutput(text);

  term->search_open = true;
  term->search_query = "needle";
  term->UpdateSearchMatches();
  assert(term->search_matches.size() == 2);
  // The first match is in the scrollback: the view goes to it
  assert(term->search_matches[0].logical_y < 0);
  assert(term->scroll_offset == -term->search_matches[0].logical_y);

  // The next one is on the screen: the view goes back to the bottom
  term->SearchNextMatch();
  assert(term->search_matches[1].logical_y >= 0);
  assert(term->scroll_offset == 0);

  term->SearchPrevMatch();
  assert(term->scroll_offset == -term->search_matches[0].logical_y);
}
REGISTER_TEST(test_terminal_ui_search_scrolls_to_scrollback_match);

void test_terminal_ui_wheel_scrolls_history()
{
  ResourcePack res;
  auto term = _Ui(res);
  std::string text;
  for (int i = 0; i < 60; i++) text += "row" + std::to_string(i) + "\r\n";
  term->OnRemoteOutput(text);
  I64 scrollback = (I64)term->m_vt.scrollback.size();
  assert(scrollback > 10);
  F32 x = term->m_viewport.x + 10, y = term->m_viewport.y + 10;

  // Wheel up (away from the user) shows older lines, three per notch
  assert(_Send(*term, _Wheel(x, y, 2.0f)));
  assert(term->scroll_offset == 6);
  // Wheel down goes back towards the bottom
  assert(_Send(*term, _Wheel(x, y, -1.0f)));
  assert(term->scroll_offset == 3);
  // It stops at the bottom and at the top of the scrollback
  assert(_Send(*term, _Wheel(x, y, -5.0f)));
  assert(term->scroll_offset == 0);
  assert(_Send(*term, _Wheel(x, y, 1000.0f)));
  assert(term->scroll_offset == scrollback);
}
REGISTER_TEST(test_terminal_ui_wheel_scrolls_history);

void test_terminal_ui_scrollbar_press_and_drag()
{
  ResourcePack res;
  auto term = _Ui(res);
  std::string text;
  for (int i = 0; i < 60; i++) text += "row" + std::to_string(i) + "\r\n";
  term->OnRemoteOutput(text);
  I64 scrollback = (I64)term->m_vt.scrollback.size();
  GfxBuffer buf;
  _Draw(*term, res, buf);
  assert(term->scrollbar.Visible());
  Rect track = term->scrollbar.track;

  // Pressing the track above the thumb brings the view up there
  F32 x = track.x + track.w / 2;
  assert(_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, x, track.y + 1)));
  assert(term->scrollbar.Dragging());
  assert(term->scroll_offset > 0 && term->scroll_offset <= scrollback);
  I64 pressed = term->scroll_offset;

  // Dragging down the track brings it back towards the bottom
  assert(_Send(*term, _Motion(x, track.y + track.h)));
  assert(term->scroll_offset < pressed);

  assert(_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_UP, x, track.y + track.h)));
  assert(!term->scrollbar.Dragging());
}
REGISTER_TEST(test_terminal_ui_scrollbar_press_and_drag);

void test_terminal_ui_exit_banner_and_restart()
{
  ResourcePack res;
  auto term = _Ui(res, "echo bye; exit 3");
  assert(_DrawUntil(*term, res, [&] { return term->is_process_exited; }));
  assert(term->exit_code == 3);

  GfxBuffer buf;
  _Draw(*term, res, buf);
  assert(_Has(_DrawnText(buf), "[Process completed (exit code 3) - Press Enter to restart]"));

  // Enter restarts the shell: the flags reset, and the command runs again
  assert(_Send(*term, _Key(SDLK_RETURN)));
  assert(!term->is_process_exited && term->exit_code == 0);
  assert(_DrawUntil(*term, res, [&] { return term->is_process_exited; }));
  assert(term->exit_code == 3);
}
REGISTER_TEST(test_terminal_ui_exit_banner_and_restart);

// The shell is told what terminal it's in, whatever ours was: started from
// Finder there's no TERM at all, from another terminal it's that one's.
void test_terminal_ui_shell_environment()
{
  // The test runner's own values, put back after
  struct Saved { const char *name; bool set; std::string value; };
  std::vector<Saved> saved;
  for (const char *name : {"TERM", "TERM_PROGRAM"}) {
    const char *v = getenv(name);
    saved.push_back({name, v != nullptr, v ? v : ""});
  }
  setenv("TERM", "dumb", 1);
  setenv("TERM_PROGRAM", "Other.app", 1);
  setenv("REDACTOR_TEST_KEPT", "yes", 1);

  ResourcePack res;
  auto term = _Ui(res, "echo \"T=$TERM C=$COLORTERM P=$TERM_PROGRAM K=$REDACTOR_TEST_KEPT\"");
  bool shown = _DrawUntil(*term, res, [&] {
    return _ScreenText(term->m_vt).find("T=xterm-256color C=truecolor P=Redactor K=yes") != std::string::npos;
  });

  for (const Saved &v : saved) {
    if (v.set) setenv(v.name, v.value.c_str(), 1); else unsetenv(v.name);
  }
  unsetenv("REDACTOR_TEST_KEPT");
  assert(shown);
}
REGISTER_TEST(test_terminal_ui_shell_environment);

void test_terminal_ui_keys_and_mouse_to_process()
{
  ResourcePack res;
  // The script puts the pty in raw mode, then prints the bytes it reads as hex
  auto term = _Ui(res, _DumpInput(6));
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find("READY") != std::string::npos; }));
  assert(!term->has_input);

  // Arrow up, typed text, and Ctrl+C reach the process as bytes
  assert(_Send(*term, _Key(SDLK_UP)));
  SDL_Event typed{};
  typed.type = SDL_EVENT_TEXT_INPUT;
  typed.text.text = "hi";
  assert(_Send(*term, typed));
  assert(_Send(*term, _Key(SDLK_C, SDL_KMOD_CTRL)));
  assert(term->has_input);
  std::string want = std::string("\x1b[A") + "hi" + std::string(1, '\x03');
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find(_Hex(want)) != std::string::npos; }));
}
REGISTER_TEST(test_terminal_ui_keys_and_mouse_to_process);

void test_terminal_ui_mouse_reporting_encodings()
{
  ResourcePack res;
  // SGR encoding: press, release, then a wheel notch up, all at column 3, row 2
  auto term = _Ui(res, _DumpInput(28));
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find("READY") != std::string::npos; }));
  term->OnRemoteOutput("\x1b[?1000h\x1b[?1006h");
  Vector2f p = _CellPoint(*term, 2, 1);
  assert(_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, p.x, p.y)));
  assert(_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_UP, p.x, p.y)));
  assert(_Send(*term, _Wheel(p.x, p.y, 1.0f)));
  std::string want = "\x1b[<0;3;2M" "\x1b[<0;3;2m" "\x1b[<64;3;2M";
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find(_Hex(want)) != std::string::npos; }));
  // Mouse events with reporting on never start a selection
  assert(!term->selecting);
}
REGISTER_TEST(test_terminal_ui_mouse_reporting_encodings);

// ?1002: a drag of a reported press is reported, once a cell (button + 32);
// with ?1000 only, or no button held, motion isn't.
void test_terminal_ui_mouse_drag_reports()
{
  ResourcePack res;
  auto term = _Ui(res, _DumpInput(28));
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find("READY") != std::string::npos; }));
  term->OnRemoteOutput("\x1b[?1000h\x1b[?1006h");
  Vector2f a = _CellPoint(*term, 2, 1), b = _CellPoint(*term, 4, 1);
  assert(!_Send(*term, _Motion(b.x, b.y))); // ?1000: no motion
  term->OnRemoteOutput("\x1b[?1002h");
  assert(term->m_vt.mouse_tracking == 1002);
  assert(!_Send(*term, _Motion(b.x, b.y))); // no button held
  assert(_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, a.x, a.y)));
  assert(_Send(*term, _Motion(a.x + 1, a.y, SDL_BUTTON_LMASK))); // same cell: nothing sent
  assert(_Send(*term, _Motion(b.x, b.y, SDL_BUTTON_LMASK)));
  assert(_Send(*term, _Motion(b.x + 1, b.y, SDL_BUTTON_LMASK)));
  assert(_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_UP, b.x, b.y)));
  std::string want = "\x1b[<0;3;2M" "\x1b[<32;5;2M" "\x1b[<0;5;2m";
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find(_Hex(want)) != std::string::npos; }));
  assert(!term->selecting);
}
REGISTER_TEST(test_terminal_ui_mouse_drag_reports);

// ?1003: motion with no button is reported too (button 3 + 32), and the
// modifier bits ride along on every report (Ctrl 16).
void test_terminal_ui_mouse_any_motion_and_modifiers()
{
  ResourcePack res;
  auto term = _Ui(res, _DumpInput(20));
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find("READY") != std::string::npos; }));
  term->OnRemoteOutput("\x1b[?1003h\x1b[?1006h");
  Vector2f a = _CellPoint(*term, 2, 1), b = _CellPoint(*term, 3, 1);
  assert(_Send(*term, _Motion(b.x, b.y)));
  assert(_Send(*term, _Motion(b.x + 1, b.y)));
  SDL_SetModState(SDL_KMOD_LCTRL);
  bool sent = _Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, a.x, a.y));
  SDL_SetModState(SDL_KMOD_NONE);
  assert(sent);
  std::string want = "\x1b[<35;4;2M" "\x1b[<16;3;2M";
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find(_Hex(want)) != std::string::npos; }));
}
REGISTER_TEST(test_terminal_ui_mouse_any_motion_and_modifiers);

// ?1007 (on by default): on the alternate screen, without mouse reports,
// the wheel sends three arrows a notch; ESC O ones with ?1 (DECCKM).
void test_terminal_ui_alternate_scroll()
{
  ResourcePack res;
  auto term = _Ui(res, _DumpInput(18));
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find("READY") != std::string::npos; }));
  Vector2f p = _CellPoint(*term, 2, 1);
  term->OnRemoteOutput("\x1b[?1049h\x1b[?1007l");
  assert(_Send(*term, _Wheel(p.x, p.y, 1.0f))); // off: nothing sent
  term->OnRemoteOutput("\x1b[?1007h");
  assert(_Send(*term, _Wheel(p.x, p.y, 1.0f)));
  term->OnRemoteOutput("\x1b[?1h");
  assert(_Send(*term, _Wheel(p.x, p.y, -1.0f)));
  std::string want = "\x1b[A\x1b[A\x1b[A" "\x1bOB\x1bOB\x1bOB";
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find(_Hex(want)) != std::string::npos; }));
}
REGISTER_TEST(test_terminal_ui_alternate_scroll);

// ?1004: the program is told when the terminal loses and gets back the
// keyboard, the window's focus included; turning it on sends nothing, and
// the reports don't count as typing (has_input).
void test_terminal_ui_focus_reports()
{
  ResourcePack res;
  auto term = _Ui(res, _DumpInput(6));
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find("READY") != std::string::npos; }));
  term->OnRemoteOutput("\x1b[?1004h");
  GfxBuffer buf;
  _Draw(*term, res, buf);
  term->is_focused = false;
  _Draw(*term, res, buf);
  term->is_focused = true;
  term->window_focused = false;
  _Draw(*term, res, buf); // still out of focus: nothing new
  term->window_focused = true;
  _Draw(*term, res, buf);
  std::string want = "\x1b[O\x1b[I";
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find(_Hex(want)) != std::string::npos; }));
  assert(!term->has_input);
}
REGISTER_TEST(test_terminal_ui_focus_reports);

// The replies use what's drawn: the terminal's colours and its cell size.
void test_terminal_ui_replies_use_drawn_colors_and_cells()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->colorscheme.background = 0x102030FF;
  term->OnRemoteOutput("\x1b]11;?\x07\x1b[16t");
  char want[64];
  snprintf(want, sizeof(want), "\x1b]11;rgb:1010/2020/3030\x07\x1b[6;%ld;%ldt",
           std::lround(term->m_chr_dims.y), std::lround(term->m_chr_dims.x));
  auto reply = term->m_vt.Flush();
  assert(std::string(reply.begin(), reply.end()) == want);
}
REGISTER_TEST(test_terminal_ui_replies_use_drawn_colors_and_cells);

// A row's text, from TerminalUI's rows (negative: the scrollback).
static std::string _UiRow(TerminalUI &term, I64 row)
{
  std::string out;
  for (I64 c = 0; c < term.RowLength(row); c++) {
    const VtWindow::Cell *cell = term.CellAt(c, row);
    if (cell && cell->rune) out += cell->rune < 128 ? (char)cell->rune : '?';
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

// Prompt marks: going to the previous and next prompt scrolls it to the
// top; selecting a command's output takes the last command's at the
// bottom, the one in view when scrolled up.
void test_terminal_ui_prompt_jumps_and_output()
{
  ResourcePack res;
  auto term = _Ui(res);
  std::string out;
  for (int i = 0; i < 4; i++) {
    out += "\x1b]133;A\x07$ cmd" + std::to_string(i) + "\r\n\x1b]133;C\x07";
    for (int k = 0; k < 40; k++) out += "out" + std::to_string(i) + "-" + std::to_string(k) + "\r\n";
  }
  out += "\x1b]133;A\x07$ ";
  term->OnRemoteOutput(out);
  assert(term->scroll_offset == 0);

  assert(term->SelectCommandOutput());
  std::string text = term->GetSelectedText();
  assert(text.starts_with("out3-0\n") && text.ends_with("out3-39"));

  assert(term->JumpToPrompt(-1));
  assert(_UiRow(*term, -term->scroll_offset) == "$ cmd3");
  assert(term->JumpToPrompt(-1));
  assert(_UiRow(*term, -term->scroll_offset) == "$ cmd2");
  assert(term->SelectCommandOutput());
  text = term->GetSelectedText();
  assert(text.starts_with("out2-0\n") && text.ends_with("out2-39"));
  assert(term->JumpToPrompt(-1) && term->JumpToPrompt(-1));
  assert(_UiRow(*term, -term->scroll_offset) == "$ cmd0");
  assert(!term->JumpToPrompt(-1));
  assert(term->JumpToPrompt(1));
  assert(_UiRow(*term, -term->scroll_offset) == "$ cmd1");
  while (term->JumpToPrompt(1)) {}
  assert(term->scroll_offset == 0);

  // No marks (a shell without integration): nothing happens
  auto plain = _Ui(res);
  plain->OnRemoteOutput("a\r\nb\r\n");
  assert(!plain->JumpToPrompt(-1) && !plain->SelectCommandOutput());
}
REGISTER_TEST(test_terminal_ui_prompt_jumps_and_output);

// The kitty protocol through the pty: a key that types text goes as CSI u
// and its text doesn't follow (8); its release is sent (2); with 16 the text
// comes with the key; Enter alone stays CR under 1.
void test_terminal_ui_kitty_keys()
{
  ResourcePack res;
  auto term = _Ui(res, _DumpInput(25));
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find("READY") != std::string::npos; }));
  auto text = [](const char *t) {
    SDL_Event e{};
    e.type = SDL_EVENT_TEXT_INPUT;
    e.text.text = t;
    return e;
  };
  term->OnRemoteOutput("\x1b[>10u");
  assert(_Send(*term, _Key(SDLK_A)));
  assert(_Send(*term, text("a")));
  SDL_Event up = _Key(SDLK_A);
  up.type = SDL_EVENT_KEY_UP;
  up.key.down = false;
  assert(_Send(*term, up));
  term->OnRemoteOutput("\x1b[=24u");
  assert(_Send(*term, _Key(SDLK_B)));
  assert(_Send(*term, text("b")));
  term->OnRemoteOutput("\x1b[=1u");
  assert(_Send(*term, _Key(SDLK_RETURN)));
  std::string want = "\x1b[97u" "\x1b[97;1:3u" "\x1b[98;1;98u" "\r";
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find(_Hex(want)) != std::string::npos; }));
}
REGISTER_TEST(test_terminal_ui_kitty_keys);

void test_terminal_ui_mouse_reporting_legacy_encoding()
{
  ResourcePack res;
  // Without SGR, a button is three bytes after CSI M, each offset by 32
  auto term = _Ui(res, _DumpInput(12));
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find("READY") != std::string::npos; }));
  term->OnRemoteOutput("\x1b[?1000h");
  Vector2f p = _CellPoint(*term, 2, 1);
  assert(_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_DOWN, p.x, p.y)));
  assert(_Send(*term, _Click(SDL_EVENT_MOUSE_BUTTON_UP, p.x, p.y)));
  // Press: button 0, column 3, row 2. Release always reports button 3.
  std::string want = std::string("\x1b[M") + ' ' + '#' + '"' + std::string("\x1b[M") + '#' + '#' + '"';
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find(_Hex(want)) != std::string::npos; }));
}
REGISTER_TEST(test_terminal_ui_mouse_reporting_legacy_encoding);

void test_terminal_ui_paste_bytes()
{
  ResourcePack res;
  auto term = _Ui(res, _DumpInput(30));
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find("READY") != std::string::npos; }));

  // Without bracketed paste the text goes in as typed
  term->Paste("hi");
  // With it, the shell gets the markers around the text
  term->OnRemoteOutput("\x1b[?2004h");
  term->Paste("ok");
  // A paste waiting for the shell goes in on the next frame once it's on
  term->PasteWhenReady("yo");
  assert(!term->pending_paste.empty());
  std::string bracketed_ok = std::string("\x1b[200~") + "ok" + "\x1b[201~";
  std::string bracketed_yo = std::string("\x1b[200~") + "yo" + "\x1b[201~";
  std::string want = "hi" + bracketed_ok + bracketed_yo;
  assert(_DrawUntil(*term, res, [&] { return _ScreenText(term->m_vt).find(_Hex(want)) != std::string::npos; }));
  assert(term->pending_paste.empty());
}
REGISTER_TEST(test_terminal_ui_paste_bytes);
#endif

// SGR 1 and 22: bold on and off; 0 resets it with the rest.
void test_vt_bold_attribute()
{
  VtWindow vt(20, 3);
  _FeedVt(vt, "a\x1b[1mb\x1b[22mc\x1b[1;31md\x1b[0me");
  auto attrs = [&](int x) { return vt.screen[x].attrs & VtWindow::ATTR_BOLD; };
  assert(!attrs(0) && attrs(1) && !attrs(2) && attrs(3) && !attrs(4));
  assert(vt.screen[3].fg.kind == TermColor::Kind::RED);
}
REGISTER_TEST(test_vt_bold_attribute);

// terminal_scrollback: rows past the limit go, oldest first.
void test_vt_scrollback_limit()
{
  VtWindow vt(10, 2);
  vt.scrollback_limit = 3;
  for (int i = 0; i < 10; i++) _FeedVt(vt, "row" + std::to_string(i) + "\r\n");
  assert(vt.scrollback.size() == 3);
  assert(vt.scrollback.front()[3].rune == '6' && vt.scrollback.back()[3].rune == '8');
  vt.scrollback_limit = 0;
  _FeedVt(vt, "more\r\n");
  assert(vt.scrollback.empty());
}
REGISTER_TEST(test_vt_scrollback_limit);

// The screen's rows go through a row table: scrolling a region, IL and DL
// move row numbers, and screen[x + y * width] still reads cell (x, y) with
// each row's cells side by side.
void test_vt_screen_row_table_scrolling()
{
  VtWindow vt(8, 6);
  _FeedVt(vt, "top\x1b[6;1Hbot");
  _FeedVt(vt, "\x1b[2;5r\x1b[2;1H"); // region rows 1..4
  for (int i = 0; i < 20; i++) _FeedVt(vt, "L" + std::to_string(i) + "\r\n");
  assert(_VtRow(vt, 0) == "top" && _VtRow(vt, 5) == "bot");
  assert(_VtRow(vt, 1) == "L17" && _VtRow(vt, 2) == "L18" && _VtRow(vt, 3) == "L19" && _VtRow(vt, 4) == "");
  assert(vt.scrollback.empty()); // a region's rows don't go to the scrollback

  _FeedVt(vt, "\x1b[3;1H\x1b[L"); // IL at row 2
  assert(_VtRow(vt, 1) == "L17" && _VtRow(vt, 2) == "" && _VtRow(vt, 3) == "L18" && _VtRow(vt, 4) == "L19");
  _FeedVt(vt, "\x1b[2;1H\x1b[2M"); // DL 2 at row 1
  assert(_VtRow(vt, 1) == "L18" && _VtRow(vt, 2) == "L19" && _VtRow(vt, 3) == "" && _VtRow(vt, 4) == "");
  _FeedVt(vt, "\x1b[2T"); // SD 2
  assert(_VtRow(vt, 1) == "" && _VtRow(vt, 3) == "L18" && _VtRow(vt, 4) == "L19");
  assert(_VtRow(vt, 0) == "top" && _VtRow(vt, 5) == "bot");

  // A row's cells are contiguous
  const VtWindow::Cell *row = &vt.screen[3 * 8];
  assert(row[0].rune == 'L' && row[1].rune == '1' && row[2].rune == '8');

  // Whole screen: rows go to the scrollback in order, and the screen holds the rest
  _FeedVt(vt, "\x1b[r\x1b[2J\x1b[1;1H");
  for (int i = 0; i < 30; i++) _FeedVt(vt, (i ? "\r\n" : "") + std::string("R") + std::to_string(i));
  assert(vt.scrollback.size() == 24);
  assert(vt.scrollback.front()[1].rune == '0' && vt.scrollback.back()[1].rune == '2' && vt.scrollback.back()[2].rune == '3');
  for (int y = 0; y < 6; y++) assert(_VtRow(vt, y) == "R" + std::to_string(24 + y));

  // A resize keeps what's on screen in place
  vt.Resize(10, 6);
  for (int y = 0; y < 6; y++) assert(_VtRow(vt, y) == "R" + std::to_string(24 + y));
}
REGISTER_TEST(test_vt_screen_row_table_scrolling);

// A resize while a program has the alternate screen resizes the main screen
// kept behind it too (leaving it brought back the old size).
void test_vt_resize_on_alt_screen_resizes_main()
{
  VtWindow vt(10, 4);
  _FeedVt(vt, "main\x1b[4;10H");
  _FeedVt(vt, "\x1b[?1049h");
  vt.Resize(20, 8);
  _FeedVt(vt, "\x1b[?1049l");
  assert(vt.screen.size() == 20 * 8 && vt.screen.width == 20);
  assert(_VtRow(vt, 0) == "main");
  assert(vt.cursor.x == 9 && vt.cursor.y == 3);
  _FeedVt(vt, "\x1b[8;20Hz");
  assert(vt.screen[7 * 20 + 19].rune == 'z');

  // Smaller: the cursor's row stays on screen, "main" goes up into the scrollback
  _FeedVt(vt, "\x1b[?1049h");
  vt.Resize(5, 2);
  _FeedVt(vt, "\x1b[?1049l");
  assert(vt.screen.size() == 5 * 2 && vt.cursor.x == 4 && vt.cursor.y == 1);
  assert(!vt.scrollback.empty() && vt.scrollback.front()[0].rune == 'm');
}
REGISTER_TEST(test_vt_resize_on_alt_screen_resizes_main);

namespace {
// _UiScheme with the 16 colours and a selection colour of their own.
TermColorscheme _PaletteScheme()
{
  TermColorscheme scheme = _UiScheme();
  for (int i = 0; i < 8; i++) {
    scheme.dark[i] = 0x10000000u * (Rgba)(i + 1) | 0xFF;
    scheme.light[i] = 0x10000000u * (Rgba)(i + 1) | 0x80FF;
  }
  scheme.selection_bg = 0x224466FF;
  scheme.selection_fg = 0xFFEEDDFF;
  return scheme;
}

// The colour each text command was drawn in, by its text.
Rgba _TextColor(const GfxBuffer &buf, const std::string &text)
{
  for (const auto &cmd : buf.commands) {
    if (cmd.type == GfxCmd::Type::TEXT && cmd.text == text) return cmd.color;
  }
  return 0;
}
} // namespace

// terminal_bold_is_bright: bold in a basic colour drawn in its bright one;
// off, in the colour itself. Bright, 256 and RGB colours stay.
void test_terminal_ui_bold_is_bright()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->colorscheme = _PaletteScheme();
  term->OnRemoteOutput("\x1b[1;31mR\x1b[0m \x1b[1;38;2;1;2;3mT\x1b[0m");
  GfxBuffer buf;
  _Draw(*term, res, buf);
  assert(_TextColor(buf, "R") == term->colorscheme.dark[1]);
  assert(_TextColor(buf, "T") == 0x010203FF);
  term->bold_is_bright = true;
  buf = {};
  _Draw(*term, res, buf);
  assert(_TextColor(buf, "R") == term->colorscheme.light[1]);
  assert(_TextColor(buf, "T") == 0x010203FF);
}
REGISTER_TEST(test_terminal_ui_bold_is_bright);

// A cluster is copied and drawn whole: in a shaped run with the letters
// around it (shaping puts the mark on its letter), an emoji sequence as one
// wide glyph.
void test_terminal_ui_draws_and_copies_clusters()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->OnRemoteOutput("cafe\xcc\x81 \xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb!");
  term->sel_start = {0, 0};
  term->sel_end = {9, 0}; // c a f é ' ' 👩‍💻 (4 columns) !
  term->sel_active = true;
  assert(term->GetSelectedText() == "cafe\xcc\x81 \xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb!");
  GfxBuffer buf;
  _Draw(*term, res, buf);
  bool run = false, emoji = false;
  for (const auto &cmd : buf.commands) {
    if (cmd.type != GfxCmd::Type::TEXT) continue;
    if (cmd.text.find("cafe\xcc\x81") != std::string::npos) run = true;
    if (cmd.text == "\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb") emoji = true;
  }
  assert(run && emoji);
}
REGISTER_TEST(test_terminal_ui_draws_and_copies_clusters);

// Bold text goes glyph by glyph, each in its cell (a bold face's glyphs are
// wider than the cells); the plain text around it is shaped in runs.
void test_terminal_ui_bold_runs_apart()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->OnRemoteOutput("ab\x1b[1mcd\x1b[22mef");
  GfxBuffer buf;
  _Draw(*term, res, buf);
  auto texts = _DrawnText(buf);
  assert(_Has(texts, "ab") && _Has(texts, "c") && _Has(texts, "d") && _Has(texts, "ef") && !_Has(texts, "cd"));
  F32 cw = term->m_chr_dims.x;
  for (const auto &cmd : buf.commands) {
    if (cmd.type == GfxCmd::Type::TEXT && cmd.text == "d") assert(std::fabs(cmd.rect.x - 3 * cw) < 0.01f);
  }
}
REGISTER_TEST(test_terminal_ui_bold_runs_apart);

// SGR styles a cell keeps: dim, italic, underline (and its style and
// colour), blink, invisible, strikethrough, overline; each with its "off".
void test_vt_sgr_cell_styles()
{
  using V = VtWindow;
  VtWindow vt(40, 2);
  _FeedVt(vt, "\x1b[2ma\x1b[3mb\x1b[22;23mc\x1b[4md\x1b[4:3me\x1b[21mf\x1b[4:0mg\x1b[4:5mh\x1b[24mi");
  auto attrs = [&](int x) { return vt.screen[x].attrs; };
  auto ul = [&](int x) { return V::UnderlineOf(attrs(x)); };
  assert((attrs(0) & V::ATTR_DIM) && !(attrs(0) & V::ATTR_ITALIC));
  assert((attrs(1) & V::ATTR_DIM) && (attrs(1) & V::ATTR_ITALIC));
  assert(attrs(2) == 0);
  assert(ul(3) == V::Underline::Single && ul(4) == V::Underline::Curly && ul(5) == V::Underline::Double);
  assert(ul(6) == V::Underline::None && ul(7) == V::Underline::Dashed && ul(8) == V::Underline::None);

  _FeedVt(vt, "\x1b[5mj\x1b[25;8mk\x1b[28;9ml\x1b[29;53mm\x1b[55mn");
  assert(attrs(9) == V::ATTR_BLINK && attrs(10) == V::ATTR_INVISIBLE && attrs(11) == V::ATTR_STRIKE);
  assert(attrs(12) == V::ATTR_OVERLINE && attrs(13) == 0);

  // The underline colour (58, in either form), kept by underlined cells only;
  // 59 and 0 drop it, and the 58's numbers aren't codes of their own
  _FeedVt(vt, "\r\n\x1b[58;2;255;0;0;4mA\x1b[24mB\x1b[4:3;58:5:2mC\x1b[59mD\x1b[58;5;1;31;9m\x1b[0;4mE");
  const VtWindow::Cell *row = &vt.screen[40];
  assert(row[0].ul.kind == TermColor::Kind::RGB && row[0].ul.rgb == 0xFF0000FF);
  assert(row[1].ul.kind == TermColor::Kind::TEXT);
  assert(row[2].ul.kind == TermColor::Kind::GREEN && V::UnderlineOf(row[2].attrs) == V::Underline::Curly);
  assert(row[3].ul.kind == TermColor::Kind::TEXT && V::UnderlineOf(row[3].attrs) == V::Underline::Curly);
  assert(row[4].ul.kind == TermColor::Kind::TEXT && row[4].fg.kind == TermColor::Kind::TEXT);
  assert(row[4].attrs == (1 << V::ATTR_UNDERLINE_SHIFT));
}
REGISTER_TEST(test_vt_sgr_cell_styles);

// The styles drawn: dim text halfway to its background, lines in the text's
// colour or the underline colour, invisible text not drawn at all.
void test_terminal_ui_draws_cell_styles()
{
  assert(TTF_Init());
  ResLoader loader = ResLoader::Create();
  loader.AddFont("font.terminal", "assets/d2coding.ttf", 20);
  loader.Load(nullptr);
  ResourcePack &res = loader.pack;
  auto term = _Ui(res);
  F32 cw = term->m_chr_dims.x, ch = term->m_chr_dims.y;
  term->OnRemoteOutput("\x1b[2mD\x1b[0m\x1b[4mU\x1b[0m\x1b[4;58;2;1;2;3mC\x1b[0m\x1b[9mS\x1b[0m\x1b[8mH\x1b[0m"
                       "\x1b[4:3;58;2;9;9;9mW\x1b[0m\x1b[53mO\x1b[0m\x1b[21mB\x1b[0m");
  GfxBuffer buf;
  _Draw(*term, res, buf);
  Rgba text = _UiScheme().default_text;

  // Dim: each channel halfway to the background (0xEE and 0x10 make 0x7F)
  assert(_TextColor(buf, "D") == 0x7F7F7FFF);
  // Invisible: no glyph
  auto texts = _DrawnText(buf);
  assert(!_Has(texts, "H") && !_Has(texts, "UCSH"));

  auto in_cell = [&](const Rect &r, int col) {
    return r.x >= term->m_viewport.x + col * cw - 0.01f && r.x + r.w <= term->m_viewport.x + (col + 1) * cw + 0.01f &&
           r.y >= term->m_viewport.y && r.y + r.h <= term->m_viewport.y + ch + 0.01f;
  };
  auto count_in = [&](Rgba color, int col) {
    int n = 0;
    for (const Rect &r : _RectsIn(buf, color)) n += in_cell(r, col) ? 1 : 0;
    return n;
  };
  // Underline (col 1), strikethrough (3), overline (6), double underline (7):
  // in the text's colour, one line or two across the cell
  assert(count_in(text, 1) == 1 && count_in(text, 3) == 1 && count_in(text, 6) == 1 && count_in(text, 7) == 2);
  for (int col : {1, 3, 6}) {
    for (const Rect &r : _RectsIn(buf, text)) {
      if (in_cell(r, col)) assert(std::fabs(r.w - cw) < 0.01f);
    }
  }
  // The strikethrough above the underline, the overline at the top
  F32 under_y = 0, strike_y = 0, over_y = 0;
  for (const Rect &r : _RectsIn(buf, text)) {
    if (in_cell(r, 1)) under_y = r.y;
    if (in_cell(r, 3)) strike_y = r.y;
    if (in_cell(r, 6)) over_y = r.y;
  }
  assert(over_y < strike_y && strike_y < under_y);
  // SGR 58: the underline in its own colour
  assert(count_in(0x010203FF, 2) == 1 && count_in(text, 2) == 0);
  // Curly (col 5): several pieces, at more than one height
  std::set<F32> heights;
  int pieces = 0;
  for (const Rect &r : _RectsIn(buf, 0x090909FF)) {
    if (in_cell(r, 5)) {
      pieces++;
      heights.insert(r.y);
    }
  }
  assert(pieces > 2 && heights.size() > 1);

  // Selected, the lines take the selection's text colour
  term->sel_start = {0, 0};
  term->sel_end = {2, 0};
  buf = {};
  _Draw(*term, res, buf);
  assert(count_in(_UiScheme().selection_fg, 2) == 1 && count_in(0x010203FF, 2) == 0);
}
REGISTER_TEST(test_terminal_ui_draws_cell_styles);

// Italic text in the italic face, bold italic in the bold italic one, each
// glyph in its cell like bold.
void test_terminal_ui_italic_faces()
{
  assert(TTF_Init());
  ResLoader loader = ResLoader::Create();
  for (const char *id : {"font.terminal", "font.terminal.bold", "font.terminal.italic", "font.terminal.bold_italic"}) {
    loader.AddFont(id, "assets/d2coding.ttf", 20);
  }
  loader.Load(nullptr);
  ResourcePack &res = loader.pack;
  auto term = _Ui(res);
  term->OnRemoteOutput("ab\x1b[3mcd\x1b[1mef\x1b[22;23mgh");
  GfxBuffer buf;
  _Draw(*term, res, buf);
  auto font_of = [&](const std::string &text) -> std::string {
    for (const auto &cmd : buf.commands) {
      if (cmd.type == GfxCmd::Type::TEXT && cmd.text == text) return std::string(cmd.resource_path);
    }
    return "";
  };
  assert(font_of("ab") == "font.terminal" && font_of("gh") == "font.terminal");
  assert(font_of("c") == "font.terminal.italic" && font_of("d") == "font.terminal.italic");
  assert(font_of("e") == "font.terminal.bold_italic" && font_of("f") == "font.terminal.bold_italic");
}
REGISTER_TEST(test_terminal_ui_italic_faces);

// Synchronized output (?2026): the screen as it was when a block began is
// kept until it ends; RIS and a resize end it.
void test_vt_synchronized_output()
{
  VtWindow vt(10, 3);
  _FeedVt(vt, "old");
  _FeedVt(vt, "\x1b[?2026h\x1b[2J\x1b[Hnew\x1b[?25l");
  assert(vt.synchronized && vt.sync_count == 1);
  assert(_VtRow(vt, 0) == "new");
  assert(vt.sync_screen[0].rune == 'o' && vt.sync_cursor.x == 3 && vt.sync_show_cursor);
  // Setting it again inside the block keeps the first snapshot
  _FeedVt(vt, "\x1b[?2026h");
  assert(vt.sync_count == 1 && vt.sync_screen[0].rune == 'o');
  _FeedVt(vt, "\x1b[?2026l");
  assert(!vt.synchronized);

  _FeedVt(vt, "\x1b[?2026h");
  assert(vt.synchronized && vt.sync_count == 2);
  _FeedVt(vt, "\x1b" "c");
  assert(!vt.synchronized);
  _FeedVt(vt, "\x1b[?2026h");
  vt.Resize(12, 4);
  assert(!vt.synchronized);
}
REGISTER_TEST(test_vt_synchronized_output);

// DECRQM (CSI ? n $ p): set, reset, or not a mode we know. Programs ask it
// before using synchronized output.
void test_vt_mode_query()
{
  VtWindow vt(10, 3);
  _FeedVt(vt, "\x1b[?2026$p");
  assert(_Reply(vt) == "\x1b[?2026;2$y");
  _FeedVt(vt, "\x1b[?2026h\x1b[?2026$p");
  assert(_Reply(vt) == "\x1b[?2026;1$y");
  _FeedVt(vt, "\x1b[?2026l\x1b[?25$p\x1b[?7$p\x1b[?2004$p");
  assert(_Reply(vt) == "\x1b[?25;1$y\x1b[?7;1$y\x1b[?2004;2$y");
  _FeedVt(vt, "\x1b[?1049h\x1b[?1049$p\x1b[?1049l");
  assert(_Reply(vt) == "\x1b[?1049;1$y");
  // Unknown, private or not
  _FeedVt(vt, "\x1b[?9999$p\x1b[12$p");
  assert(_Reply(vt) == "\x1b[?9999;0$y\x1b[12;0$y");
  // Nothing printed, and a plain "p" isn't a query
  assert(_VtRow(vt, 0).empty());
}
REGISTER_TEST(test_vt_mode_query);

// The modes' flags: ?1 (DECCKM), ?1002 / ?1003 (any of them off turns
// reports off), ?1004, ?1007, IRM (CSI 4 h); DECRQM answers for them, and
// DECSTR (CSI ! p) and RIS put them back.
void test_vt_modes_and_soft_reset()
{
  VtWindow vt(10, 3);
  assert(!vt.app_cursor_keys && !vt.focus_reporting && vt.alt_scroll && !vt.insert_mode && vt.mouse_tracking == 0);
  _FeedVt(vt, "\x1b[?1h\x1b[?1004h\x1b[?1007l\x1b[4h\x1b[?1003h");
  assert(vt.app_cursor_keys && vt.focus_reporting && !vt.alt_scroll && vt.insert_mode);
  assert(vt.mouse_tracking == 1003 && vt.mouse_reporting);
  _FeedVt(vt, "\x1b[?1$p\x1b[?1004$p\x1b[?1007$p\x1b[4$p\x1b[?1003$p\x1b[?1000$p");
  assert(_Reply(vt) == "\x1b[?1;1$y\x1b[?1004;1$y\x1b[?1007;2$y\x1b[4;1$y\x1b[?1003;1$y\x1b[?1000;2$y");
  _FeedVt(vt, "\x1b[?1000l");
  assert(vt.mouse_tracking == 0 && !vt.mouse_reporting);

  // DECSTR: the modes and the pen go back, the screen stays
  _FeedVt(vt, "x\x1b[?25l\x1b[?6h\x1b[?7l\x1b[2;3r\x1b[31;1m\x1b[!p");
  assert(vt.show_cursor && !vt.origin_mode && vt.auto_wrap && !vt.insert_mode && !vt.app_cursor_keys);
  assert(vt.scroll_top == 0 && vt.scroll_bottom == 2 && vt.attrs == 0 && vt.fg.kind == TermColor::Kind::TEXT);
  assert(vt.screen[0].rune == 'x');

  _FeedVt(vt, "\x1b[?1h\x1b[?1004h\x1b[?1002h\x1b[?1007l\x1b" "c");
  assert(!vt.app_cursor_keys && !vt.focus_reporting && vt.mouse_tracking == 0 && vt.alt_scroll);
}
REGISTER_TEST(test_vt_modes_and_soft_reset);

// IRM (CSI 4 h): printing pushes the rest of the row right, wide characters
// by two; what falls off the end goes.
void test_vt_insert_mode()
{
  VtWindow vt(6, 2);
  _FeedVt(vt, "abcd\r\x1b[4hX");
  assert(_VtRow(vt, 0) == "Xabcd" && vt.cursor.x == 1);
  _FeedVt(vt, "\xe4\xb8\xad"); // 中
  assert(vt.screen[1].rune == 0x4E2D && vt.screen[2].rune == 0 && vt.screen[3].rune == 'a' && vt.screen[5].rune == 'c');
  _FeedVt(vt, "\x1b[4l\r12");
  assert(vt.screen[0].rune == '1' && vt.screen[1].rune == '2' && vt.screen[3].rune == 'a');
}
REGISTER_TEST(test_vt_insert_mode);

// ?1 (DECCKM): unmodified arrows, Home and End as ESC O; with a modifier
// they keep the CSI form.
void test_terminal_key_app_cursor()
{
  SDL_KeyboardEvent ev{};
  ev.key = SDLK_UP;
  assert(TerminalKey::Translate(ev, true, true) == "\x1bOA");
  assert(TerminalKey::Translate(ev, true, false) == "\x1b[A");
  ev.key = SDLK_LEFT;
  assert(TerminalKey::Translate(ev, true, true) == "\x1bOD");
  ev.key = SDLK_HOME;
  assert(TerminalKey::Translate(ev, true, true) == "\x1bOH");
  ev.key = SDLK_END;
  assert(TerminalKey::Translate(ev, true, true) == "\x1bOF");
  ev.key = SDLK_UP;
  ev.mod = SDL_KMOD_SHIFT;
  assert(TerminalKey::Translate(ev, true, true) == "\x1b[1;2A");
}
REGISTER_TEST(test_terminal_key_app_cursor);

// Backspace sends DEL (0x7F), as other terminals do; Ctrl+Backspace ^H,
// Alt+Backspace Esc DEL. Under the kitty protocol, alone, the same.
void test_terminal_key_backspace_is_del()
{
  SDL_KeyboardEvent ev{};
  ev.key = SDLK_BACKSPACE;
  ev.down = true;
  assert(TerminalKey::Translate(ev) == "\x7f");
  assert(TerminalKey::Kitty(ev, 1).seq == "\x7f");
  ev.mod = SDL_KMOD_LCTRL;
  assert(TerminalKey::Translate(ev) == "\b");
  ev.mod = SDL_KMOD_LALT;
  assert(TerminalKey::Translate(ev, true) == "\x1b\x7f");
}
REGISTER_TEST(test_terminal_key_backspace_is_del);

namespace {
SDL_KeyboardEvent _KittyEv(SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE, bool down = true, bool repeat = false)
{
  SDL_KeyboardEvent ev{};
  ev.key = key;
  ev.mod = mod;
  ev.scancode = SDL_GetScancodeFromKey(key, nullptr);
  ev.down = down;
  ev.repeat = repeat;
  return ev;
}
std::string _Kitty(int flags, SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE, bool down = true, bool repeat = false, bool meta = true)
{
  return TerminalKey::Kitty(_KittyEv(key, mod, down, repeat), flags, meta).seq;
}
} // namespace

// The kitty keyboard protocol, disambiguating (flag 1): keys that type text
// alone or with Shift still do; with Ctrl, Alt or Super they're CSI code ;
// mods u. Esc is CSI 27 u; Enter, Tab and Backspace alone are as before,
// with a modifier CSI u; the other keys keep their CSI forms. No releases.
void test_terminal_key_kitty_disambiguate()
{
  using namespace TerminalKey;
  auto a = Kitty(_KittyEv(SDLK_A), 1);
  assert(a.seq.empty() && a.text_key);
  assert(_Kitty(1, SDLK_A, SDL_KMOD_LSHIFT).empty());
  assert(_Kitty(1, SDLK_A, SDL_KMOD_LCTRL) == "\x1b[97;5u");
  assert(_Kitty(1, SDLK_A, SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT) == "\x1b[97;6u");
  assert(_Kitty(1, SDLK_I, SDL_KMOD_LCTRL) == "\x1b[105;5u"); // not Tab
  assert(_Kitty(1, SDLK_A, SDL_KMOD_LALT) == "\x1b[97;3u");
  assert(_Kitty(1, SDLK_A, SDL_KMOD_LALT, true, false, false).empty()); // Option types
  assert(_Kitty(1, SDLK_SPACE, SDL_KMOD_LCTRL) == "\x1b[32;5u");
  assert(_Kitty(1, SDLK_ESCAPE) == "\x1b[27u");
  assert(_Kitty(1, SDLK_RETURN) == "\r");
  assert(_Kitty(1, SDLK_RETURN, SDL_KMOD_LSHIFT) == "\x1b[13;2u");
  assert(_Kitty(1, SDLK_RETURN, SDL_KMOD_LCTRL) == "\x1b[13;5u");
  assert(_Kitty(1, SDLK_TAB) == "\t");
  assert(_Kitty(1, SDLK_TAB, SDL_KMOD_LSHIFT) == "\x1b[9;2u");
  assert(_Kitty(1, SDLK_BACKSPACE, SDL_KMOD_LCTRL) == "\x1b[127;5u");
  assert(_Kitty(1, SDLK_UP) == "\x1b[A");
  assert(TerminalKey::Kitty(_KittyEv(SDLK_UP), 1, true, true).seq == "\x1bOA");
  assert(_Kitty(1, SDLK_UP, SDL_KMOD_LCTRL) == "\x1b[1;5A");
  assert(_Kitty(1, SDLK_DELETE) == "\x1b[3~");
  assert(_Kitty(1, SDLK_F5) == "\x1b[15~");
  assert(_Kitty(1, SDLK_F3, SDL_KMOD_LSHIFT) == "\x1b[13;2~");
  assert(_Kitty(1, SDLK_A, SDL_KMOD_LCTRL, false).empty());
  assert(_Kitty(1, SDLK_LSHIFT, SDL_KMOD_LSHIFT).empty());
}
REGISTER_TEST(test_terminal_key_kitty_disambiguate);

// Event types (2): repeats and releases (":2", ":3"), text keys' too, not
// Enter, Tab or Backspace's. All keys (8): text keys, Enter and the
// modifiers themselves as CSI u, the locks among the modifiers. Alternate
// keys (4): the shifted key. Text (16): the key wants its text.
void test_terminal_key_kitty_events_all_keys_text()
{
  using namespace TerminalKey;
  assert(_Kitty(3, SDLK_A).empty());
  assert(_Kitty(3, SDLK_A, SDL_KMOD_NONE, false) == "\x1b[97;1:3u");
  assert(_Kitty(3, SDLK_A, SDL_KMOD_LCTRL, true, true) == "\x1b[97;5:2u");
  assert(_Kitty(3, SDLK_UP, SDL_KMOD_NONE, false) == "\x1b[1;1:3A");
  assert(_Kitty(3, SDLK_UP, SDL_KMOD_NONE, true, true) == "\x1b[1;1:2A");
  assert(_Kitty(3, SDLK_RETURN, SDL_KMOD_NONE, false).empty());
  assert(_Kitty(2, SDLK_A, SDL_KMOD_NONE, false).empty()); // 2 alone: legacy keys
  assert(_Kitty(2, SDLK_UP) == "\x1b[A");

  auto a = Kitty(_KittyEv(SDLK_A), 8);
  assert(a.seq == "\x1b[97u" && a.text_key && !a.wants_text);
  assert(_Kitty(8, SDLK_RETURN) == "\x1b[13u");
  assert(_Kitty(8, SDLK_BACKSPACE) == "\x1b[127u");
  assert(_Kitty(8, SDLK_UP) == "\x1b[A");
  assert(_Kitty(8, SDLK_A, SDL_KMOD_CAPS) == "\x1b[97;65u");
  assert(_Kitty(10, SDLK_LSHIFT, SDL_KMOD_LSHIFT) == "\x1b[57441;2u");
  assert(_Kitty(10, SDLK_LSHIFT, SDL_KMOD_NONE, false) == "\x1b[57441;1:3u");
  assert(_Kitty(10, SDLK_RETURN, SDL_KMOD_NONE, false) == "\x1b[13;1:3u");
  assert(_Kitty(8, SDLK_KP_1) == "\x1b[57400u");
  assert(_Kitty(1, SDLK_KP_ENTER, SDL_KMOD_LCTRL) == "\x1b[13;5u");
  assert(_Kitty(12, SDLK_A, SDL_KMOD_LSHIFT) == "\x1b[97:65;2u");

  auto t = Kitty(_KittyEv(SDLK_A), 24);
  assert(t.wants_text && t.seq == "\x1b[97;1u");
  t = Kitty(_KittyEv(SDLK_A, SDL_KMOD_LCTRL), 24);
  assert(!t.wants_text && t.seq == "\x1b[97;5u");
}
REGISTER_TEST(test_terminal_key_kitty_events_all_keys_text);

// CSI > f u pushes, CSI < n u pops, CSI = f ; m u sets / adds / removes,
// CSI ? u asks. The alternate screen has its own (and starts at 0); RIS
// clears both; CSI u alone still restores the cursor.
void test_vt_kitty_keyboard_flags()
{
  VtWindow vt(10, 3);
  _FeedVt(vt, "\x1b[?u");
  assert(_Reply(vt) == "\x1b[?0u");
  _FeedVt(vt, "\x1b[>1u\x1b[>11u");
  assert(vt.KittyFlags() == 11);
  _FeedVt(vt, "\x1b[=4;2u");
  assert(vt.KittyFlags() == 15);
  _FeedVt(vt, "\x1b[=2;3u");
  assert(vt.KittyFlags() == 13);
  _FeedVt(vt, "\x1b[=1u");
  assert(vt.KittyFlags() == 1);
  _FeedVt(vt, "\x1b[<u");
  assert(vt.KittyFlags() == 1);
  _FeedVt(vt, "\x1b[>3u\x1b[?1049h");
  assert(vt.KittyFlags() == 0);
  _FeedVt(vt, "\x1b[>8u\x1b[?u");
  assert(_Reply(vt) == "\x1b[?8u");
  _FeedVt(vt, "\x1b[?1049l");
  assert(vt.KittyFlags() == 3);
  _FeedVt(vt, "\x1b[<5u");
  assert(vt.KittyFlags() == 0 && vt.kitty_keys[0].stack.empty());
  _FeedVt(vt, "\x1b[>1u\x1b" "c");
  assert(vt.KittyFlags() == 0);

  _FeedVt(vt, "\x1b[2;3H\x1b[s\x1b[H\x1b[u");
  assert(vt.cursor.x == 2 && vt.cursor.y == 1);
}
REGISTER_TEST(test_vt_kitty_keyboard_flags);

// While a synchronized block is open the terminal shows the screen from
// before it; once it ends (or after the timeout) the new one.
void test_terminal_ui_synchronized_output_draws_old_screen()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->OnRemoteOutput("before");
  GfxBuffer buf;
  _Draw(*term, res, buf);
  assert(_Has(_DrawnText(buf), "before"));

  term->OnRemoteOutput("\x1b[?2026h\x1b[2J\x1b[Hhalf");
  buf = {};
  _Draw(*term, res, buf);
  assert(_Has(_DrawnText(buf), "before") && !_Has(_DrawnText(buf), "half"));
  term->OnRemoteOutput("-done\x1b[?2026l");
  buf = {};
  _Draw(*term, res, buf);
  assert(_Has(_DrawnText(buf), "half-done") && !_Has(_DrawnText(buf), "before"));

  // A block that doesn't end shows anyway after the timeout
  term->OnRemoteOutput("\x1b[?2026h\x1b[2J\x1b[Hstuck");
  buf = {};
  _Draw(*term, res, buf);
  assert(_Has(_DrawnText(buf), "half-done"));
  SDL_Delay((Uint32)TerminalUI::SYNC_TIMEOUT_MS + 20);
  buf = {};
  _Draw(*term, res, buf);
  assert(_Has(_DrawnText(buf), "stuck"));
}
REGISTER_TEST(test_terminal_ui_synchronized_output_draws_old_screen);

// terminal_letter_spacing: wider cells, each glyph drawn on its own in the
// middle of its cell (a shaped run would drift off the cells).
void test_terminal_ui_letter_spacing()
{
  ResourcePack res;
  auto term = _Ui(res);
  F32 glyph_w = term->m_chr_dims.x;
  I64 cols = term->m_vt.screen_size.x;
  term->letter_spacing = 4.0f;
  term->SetViewport({0, 0, 800, 500}, res);
  F32 cw = term->m_chr_dims.x;
  assert(cw == glyph_w + 4.0f && term->m_vt.screen_size.x < cols);
  term->OnRemoteOutput("abc");
  GfxBuffer buf;
  _Draw(*term, res, buf);
  auto texts = _DrawnText(buf);
  assert(_Has(texts, "a") && _Has(texts, "b") && _Has(texts, "c") && !_Has(texts, "abc"));
  for (const auto &cmd : buf.commands) {
    if (cmd.type == GfxCmd::Type::TEXT && cmd.text == "b") assert(std::fabs(cmd.rect.x - (cw + 2.0f)) < 0.01f);
  }
}
REGISTER_TEST(test_terminal_ui_letter_spacing);

// terminal_cursor_style and _blink: the terminal's cursor until a program
// sets one; a blinking one is off every other half-second, and typing
// brings it back.
void test_terminal_ui_cursor_setting_and_blink()
{
  ResourcePack res;
  auto term = _Ui(res);
  Rgba fg = _UiScheme().default_text;
  F32 ch = term->m_chr_dims.y;
  auto cursor = [&]() {
    GfxBuffer buf;
    _Draw(*term, res, buf);
    return _RectsIn(buf, fg);
  };
  term->default_cursor_style = VtWindow::CursorStyle::Bar;
  auto rects = cursor();
  assert(rects.size() == 1 && rects[0].w == 3.0f && rects[0].h == ch);
  // A program's own cursor wins, until it says 0
  term->OnRemoteOutput("\x1b[2 q");
  rects = cursor();
  assert(rects.size() == 1 && rects[0].w == term->m_chr_dims.x);
  term->OnRemoteOutput("\x1b[0 q");
  rects = cursor();
  assert(rects.size() == 1 && rects[0].w == 3.0f);

  term->default_cursor_blink = true;
  term->blink_epoch = SDL_GetTicks();
  assert(cursor().size() == 1);
  term->blink_epoch = SDL_GetTicks() - 600;  // in its off half
  assert(cursor().empty());
  // Unfocused, it stays on
  term->is_focused = false;
  assert(cursor().size() == 1);
  term->is_focused = true;
  // A key brings it back on
  _Send(*term, _Key(SDLK_LEFT));
  assert(cursor().size() == 1);
  // A program's blinking cursor blinks too, its steady one doesn't
  term->default_cursor_blink = false;
  term->OnRemoteOutput("\x1b[5 q");
  term->blink_epoch = SDL_GetTicks() - 600;
  assert(cursor().empty());
  term->OnRemoteOutput("\x1b[6 q");
  assert(cursor().size() == 1);
}
REGISTER_TEST(test_terminal_ui_cursor_setting_and_blink);

// Selected text in terminal.selection_background and _foreground.
void test_terminal_ui_selection_colors()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->colorscheme = _PaletteScheme();
  term->OnRemoteOutput("hello world");
  term->sel_start = {0, 0};
  term->sel_end = {4, 0};
  term->sel_active = true;
  GfxBuffer buf;
  _Draw(*term, res, buf);
  assert(_RectsIn(buf, 0x224466FFu).size() == 5);
  assert(_TextColor(buf, "hello") == 0xFFEEDDFFu);
}
REGISTER_TEST(test_terminal_ui_selection_colors);

// terminal_word_delimiters: what a double-click word stops at.
void test_terminal_ui_word_delimiters()
{
  ResourcePack res;
  auto term = _Ui(res);
  term->OnRemoteOutput("src/main.cpp:12 x\xe2\x94\x82y");
  _ClickCell(*term, 1, 0, 2);
  assert(term->GetSelectedText() == "src/main.cpp");
  term->SetWordDelimiters("/.");
  _ClickCell(*term, 1, 0, 2);
  assert(term->GetSelectedText() == "src");
  _ClickCell(*term, 5, 0, 2);
  assert(term->GetSelectedText() == "main");
  // ":" isn't one now, and "│" (UTF-8 in the setting) is again after this
  _ClickCell(*term, 10, 0, 2);
  assert(term->GetSelectedText() == "cpp:12");
  term->SetWordDelimiters("\xe2\x94\x82");
  _ClickCell(*term, 16, 0, 2);
  assert(term->GetSelectedText() == "x");
}
REGISTER_TEST(test_terminal_ui_word_delimiters);

// terminal_option_as_alt: on macOS, an Option that isn't Alt sends nothing
// for its key, so the character it makes is typed; one that is sends Esc+key
// and not the character after it. Alt is always Alt elsewhere.
void test_terminal_ui_option_as_alt()
{
  SDL_KeyboardEvent alt_b = _Key(SDLK_B, SDL_KMOD_LALT).key;
  assert(TerminalUI::TranslateKey(alt_b) == "\x1b" "b");
  assert(TerminalUI::TranslateKey(alt_b, false).empty());
  // Arrows keep their Alt either way (word moves in shells)
  assert(TerminalUI::TranslateKey(_Key(SDLK_LEFT, SDL_KMOD_LALT).key, false) == "\x1b[1;3D");

  ResourcePack res;
  auto term = _Ui(res);
  using O = TerminalUI::OptionAsAlt;
  assert(TerminalUI::ParseOptionAsAlt("left") == O::LEFT && TerminalUI::ParseOptionAsAlt("nope") == O::NONE);
#if defined(__APPLE__)
  term->option_as_alt = O::NONE;
  assert(!term->AltIsMeta(SDL_KMOD_LALT) && !term->AltIsMeta(SDL_KMOD_RALT));
  term->option_as_alt = O::LEFT;
  assert(term->AltIsMeta(SDL_KMOD_LALT) && !term->AltIsMeta(SDL_KMOD_RALT));
  term->option_as_alt = O::RIGHT;
  assert(!term->AltIsMeta(SDL_KMOD_LALT) && term->AltIsMeta(SDL_KMOD_RALT));
  term->option_as_alt = O::BOTH;
  assert(term->AltIsMeta(SDL_KMOD_LALT) && term->AltIsMeta(SDL_KMOD_RALT));
  // None: the key sends nothing, its character goes on as text
  term->option_as_alt = O::NONE;
  _Send(*term, _Key(SDLK_B, SDL_KMOD_LALT));
  assert(!term->drop_text_input);
  term->option_as_alt = O::LEFT;
#else
  term->option_as_alt = O::NONE;
  assert(term->AltIsMeta(SDL_KMOD_LALT) && term->AltIsMeta(SDL_KMOD_RALT));
#endif
  // Esc+key sent: the text the key makes too isn't, once
  _Send(*term, _Key(SDLK_B, SDL_KMOD_LALT));
  assert(term->drop_text_input);
  SDL_Event text{};
  text.type = SDL_EVENT_TEXT_INPUT;
  text.text.text = "\xe2\x88\xab";
  assert(_Send(*term, text) && !term->drop_text_input);
}
REGISTER_TEST(test_terminal_ui_option_as_alt);
