// The terminal panel on a real window (test_app.hpp), running a plain sh.
#include "test_app.hpp"
#include "Terminal/TerminalUI.hpp"
#include "Basics/Clipboard.hpp"
#include "Services/RemoteClient.hpp"
#include <thread>

namespace {

// What the terminal shows, scrollback first, one line per row.
std::string _Screen(TerminalUI &term)
{
  std::string text;
  auto add_row = [&](const VtWindow::Cell *cells, int count) {
    std::string row;
    for (int i = 0; i < count; i++) row += cells[i].rune < 128 ? (char)cells[i].rune : '?';
    while (!row.empty() && row.back() == ' ') row.pop_back();
    text += row + "\n";
  };
  for (const auto &row : term.m_vt.scrollback) add_row(row.data(), (int)row.size());
  int cols = term.m_vt.screen_size.x;
  for (int y = 0; y < term.m_vt.screen_size.y; y++) add_row(&term.m_vt.screen[y * cols], cols);
  return text;
}

// A fresh terminal running sh, shown and focused.
TerminalUI &_OpenShell(TestApp &t)
{
  if (!std::filesystem::exists("/bin/sh")) TestSkip("no /bin/sh");
  t.app->config.terminal_cmd = {"/bin/sh"};
  assert(t.Command("workbench.action.newTerminal"));
  RedactorWindow &w = t.Window();
  w.layout.show_term = true;
  TerminalUI *term = w.GetActiveTerminal();
  assert(term);
  w.FocusTerminal(term);
  t.Frames(3);
  // Wait for the prompt: what's typed before it is echoed above it, and the
  // output then lands on the prompt's own row.
  // (sh's ends in $, or # for root.)
  bool ready = t.FramesUntil([&] {
    std::string screen = _Screen(*term);
    size_t last = screen.find_last_not_of(" \n");
    return last != std::string::npos && (screen[last] == '$' || screen[last] == '#');
  }, 2000);
  if (!ready) printf("no prompt, screen:\n%s\n", _Screen(*term).c_str());
  assert(ready);
  return *term;
}

// Types `line` and Enter into the focused terminal.
void _Run(TestApp &t, const std::string &line)
{
  t.Type(line);
  t.Key(SDLK_RETURN);
}

// Waits for `text` on screen. The typed command is on screen too, so wait for
// something only its output has (a computed $((...)), the last row of a loop).
bool _Shows(TestApp &t, TerminalUI &term, const std::string &text, int frames = 2000)
{
  bool shown = t.FramesUntil([&] { return _Screen(term).find(text) != std::string::npos; }, frames);
  if (!shown) printf("screen:\n%s\n", _Screen(term).c_str());
  return shown;
}

} // namespace

void test_app_terminal_runs_commands()
{
  TestApp t;
  TerminalUI &term = _OpenShell(t);
  _Run(t, "echo hello-$((6*7))");
  assert(_Shows(t, term, "hello-42"));
  // The shell starts in the project's folder.
  _Run(t, "pwd");
  assert(_Shows(t, term, t.workspace.filename().string()));
}
REGISTER_TEST(test_app_terminal_runs_commands);

// The terminal's own font and size (Settings > Terminal): a font apart from
// the code font's, and a bigger size fits fewer columns.
void test_app_terminal_font_settings()
{
  TestApp t;
  TerminalUI &term = _OpenShell(t);
  RedactorWindow &w = t.Window();
  auto family = [&](const char *id) { return std::string(TTF_GetFontFamilyName(w.res.pack.GetFont(id))); };
  assert(family("font.terminal") == family("font.code"));
  int cols = term.m_vt.screen_size.x;
  assert(cols > 0);

  t.app->config.terminal_font = Config::BUNDLED_FONT_UI;
  t.app->ApplyFonts();
  t.Frames(2);
  assert(family("font.terminal") != family("font.code"));
  assert(family("font.terminal") == family("font.ui"));

  t.app->config.terminal_font = "";
  t.app->ApplyFonts();
  t.app->config.terminal_font_size = Config::DEFAULT_TERMINAL_FONT_SIZE * 2;
  t.Frames(3);
  assert(family("font.terminal") == family("font.code"));
  assert(term.m_vt.screen_size.x < cols * 3 / 4);
  // The editor's code font keeps its size.
  assert(TTF_GetFontSize(w.res.pack.GetFont("font.code")) < TTF_GetFontSize(w.res.pack.GetFont("font.terminal")));
}
REGISTER_TEST(test_app_terminal_font_settings);

// Output past the screen goes to the scrollback, and the wheel scrolls back to it.
void test_app_terminal_scrollback_and_wheel()
{
  TestApp t;
  TerminalUI &term = _OpenShell(t);
  _Run(t, "i=0; while [ $i -lt 200 ]; do echo row-$i; i=$((i+1)); done; echo done-rows");
  assert(_Shows(t, term, "row-199"));
  assert(!term.m_vt.scrollback.empty());
  assert(_Screen(term).find("row-0\n") != std::string::npos);

  SDL_Event wheel{};
  wheel.type = SDL_EVENT_MOUSE_WHEEL;
  wheel.wheel.windowID = t.WindowID();
  wheel.wheel.y = 5;
  wheel.wheel.mouse_x = term.m_viewport.x + term.m_viewport.w / 2;
  wheel.wheel.mouse_y = term.m_viewport.y + term.m_viewport.h / 2;
  t.Send(wheel);
  assert(t.Frames(3) == SDL_APP_CONTINUE);
}
REGISTER_TEST(test_app_terminal_scrollback_and_wheel);

// Selecting with the mouse, copying, and pasting it back as input.
void test_app_terminal_select_copy_paste()
{
  TestApp t;
  TerminalUI &term = _OpenShell(t);
  _Run(t, "echo marker-$((2+3))");
  assert(_Shows(t, term, "marker-5"));
  term.sel_start = {0, 0};
  term.sel_end = {term.m_vt.screen_size.x - 1, term.m_vt.screen_size.y - 1};
  std::string selected = term.GetSelectedText();
  assert(selected.find("marker-5") != std::string::npos);
  // A pasted line break doesn't run anything in a shell that asked for
  // bracketed paste (bash does): the user presses Enter.
  term.Paste("echo pasted-$((1+1))");
  t.Key(SDLK_RETURN);
  assert(_Shows(t, term, "pasted-2"));
}
REGISTER_TEST(test_app_terminal_select_copy_paste);

// Find in the terminal: matches, next and previous.
void test_app_terminal_search()
{
  TestApp t;
  TerminalUI &term = _OpenShell(t);
  _Run(t, "echo needle one; echo hay; echo needle $((1+1))");
  assert(_Shows(t, term, "needle 2"));
  term.search_open = true;
  term.search_query = "needle";
  term.UpdateSearchMatches();
  assert(term.search_matches.size() >= 2);
  term.SearchNextMatch();
  term.SearchPrevMatch();
  assert(t.Frames(3) == SDL_APP_CONTINUE);
}
REGISTER_TEST(test_app_terminal_search);

// The shell exiting is noticed (and the banner shown) without waiting for a
// key; Enter restarts it.
void test_app_terminal_exit_and_restart()
{
  TestApp t;
  TerminalUI &term = _OpenShell(t);
  _Run(t, "exit 3");
  assert(t.FramesUntil([&] { return term.is_process_exited; }, 2000));
  assert(term.exit_code == 3);
  t.Frames(3);
  t.Key(SDLK_RETURN);
  assert(!term.is_process_exited);
  _Run(t, "echo back-$((4+4))");
  assert(_Shows(t, term, "back-8"));
}
REGISTER_TEST(test_app_terminal_exit_and_restart);

namespace {

// The clipboard's text; "" when there is none.
std::string _Clipboard()
{
  char *text = SDL_GetClipboardText();
  std::string out = text ? text : "";
  SDL_free(text);
  return out;
}

// The row of the terminal's screen that reads exactly `text`, or -1.
int _RowOf(TerminalUI &term, const std::string &text)
{
  for (int y = 0; y < term.m_vt.screen_size.y; y++) {
    std::string row;
    int cols = term.m_vt.screen_size.x;
    for (int x = 0; x < cols; x++) {
      Rune r = term.m_vt.screen[x + y * cols].rune;
      row += r && r < 128 ? (char)r : ' ';
    }
    while (!row.empty() && row.back() == ' ') row.pop_back();
    if (row == text) return y;
  }
  return -1;
}

// Window point at the middle of cell (col, row) of the terminal's screen.
Vector2f _CellAt(TerminalUI &term, int col, int row)
{
  return {term.m_text_origin.x + (col + 0.5f) * term.m_chr_dims.x,
          term.m_text_origin.y + (row + 0.5f) * term.m_chr_dims.y};
}

// A mouse event at window point `at`, for the first window. A motion's
// `held` buttons are down while it moves, as SDL reports them.
SDL_Event _Mouse(TestApp &t, SDL_EventType type, Vector2f at, SDL_MouseButtonFlags held = 0)
{
  SDL_Event e{};
  e.type = type;
  if (type == SDL_EVENT_MOUSE_MOTION) {
    e.motion.windowID = t.WindowID();
    e.motion.x = at.x;
    e.motion.y = at.y;
    e.motion.state = held;
  } else {
    e.button.windowID = t.WindowID();
    e.button.button = SDL_BUTTON_LEFT;
    e.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    e.button.clicks = 1;
    e.button.x = at.x;
    e.button.y = at.y;
  }
  return e;
}

} // namespace

// Dragging across a row selects it. Letting go copies it as
// terminal_copy_on_select says: not at all (macOS and Windows), to the
// clipboard, or to the primary selection (Linux), which middle-click pastes.
void test_app_terminal_drag_select_copies()
{
  TestApp t;
  TerminalUI &term = _OpenShell(t);
  _Run(t, "echo select-$((4+4))");
  assert(_Shows(t, term, "select-8"));
  int row = _RowOf(term, "select-8");
  if (row < 0) printf("screen:\n%s\n", _Screen(term).c_str());
  assert(row >= 0);

  auto drag = [&] {
    // The pointer moves over the terminal first, then the button goes down
    // and drags to the eighth cell.
    t.Send(_Mouse(t, SDL_EVENT_MOUSE_MOTION, _CellAt(term, 0, row)));
    t.Frames(1);
    t.Send(_Mouse(t, SDL_EVENT_MOUSE_BUTTON_DOWN, _CellAt(term, 0, row)));
    t.Frames(1);
    t.Send(_Mouse(t, SDL_EVENT_MOUSE_MOTION, _CellAt(term, 7, row), SDL_BUTTON_LMASK));
    t.Frames(1);
    assert(term.selecting);
    t.Send(_Mouse(t, SDL_EVENT_MOUSE_BUTTON_UP, _CellAt(term, 7, row)));
    t.Frames(1);
    assert(!term.selecting);
    assert(term.GetSelectedText() == "select-8");
  };

  // Off: the clipboard keeps what it had
  t.app->config.terminal_copy_on_select = "off";
  assert(SDL_SetClipboardText("before") == true);
  drag();
  assert(_Clipboard() == "before");

  // Clipboard
  t.app->config.terminal_copy_on_select = "clipboard";
  drag();
  assert(_Clipboard() == "select-8");

  // Primary: the primary selection, not the clipboard
  t.app->config.terminal_copy_on_select = "primary";
  assert(SDL_SetClipboardText("before") == true);
  Clipboard::SetPrimaryText("");
  drag();
  assert(_Clipboard() == "before");
  assert(Clipboard::GetPrimaryText() == "select-8");
}
REGISTER_TEST(test_app_terminal_drag_select_copies);

// Middle-click pastes the primary selection when that's where selections go
// (Linux), else the clipboard.
void test_app_terminal_middle_click_pastes_selection()
{
  TestApp t;
  TerminalUI &term = _OpenShell(t);
  auto middle_click = [&] {
    Vector2f at = _CellAt(term, 1, 1);
    // Over the terminal first, as the pointer gets there
    t.Send(_Mouse(t, SDL_EVENT_MOUSE_MOTION, at));
    t.Frames(1);
    SDL_Event e = _Mouse(t, SDL_EVENT_MOUSE_BUTTON_DOWN, at);
    e.button.button = SDL_BUTTON_MIDDLE;
    t.Send(e);
    e = _Mouse(t, SDL_EVENT_MOUSE_BUTTON_UP, at);
    e.button.button = SDL_BUTTON_MIDDLE;
    t.Send(e);
    t.Frames(1);
  };

  t.app->config.terminal_copy_on_select = "primary";
  Clipboard::SetPrimaryText("echo from-primary-$((3+4))");
  assert(SDL_SetClipboardText("echo from-clipboard-$((3+3))") == true);
  middle_click();
  t.Key(SDLK_RETURN);
  assert(_Shows(t, term, "from-primary-7"));

  t.app->config.terminal_copy_on_select = "off";
  middle_click();
  t.Key(SDLK_RETURN);
  assert(_Shows(t, term, "from-clipboard-6"));
}
REGISTER_TEST(test_app_terminal_middle_click_pastes_selection);

// Ctrl+Shift+C copies the selection, and Ctrl+Shift+V types the clipboard into the shell.
void test_app_terminal_copy_and_paste_keys()
{
  TestApp t;
  TerminalUI &term = _OpenShell(t);
  _Run(t, "echo keys-$((5+5))");
  assert(_Shows(t, term, "keys-10"));
  int row = _RowOf(term, "keys-10");
  assert(row >= 0);

  term.sel_start = {0, row};
  term.sel_end = {5, row};
  assert(SDL_SetClipboardText("") == true);
  t.Key(SDLK_C, SDL_KMOD_CTRL | SDL_KMOD_SHIFT);
  assert(_Clipboard() == "keys-1");

  // Paste the command from the clipboard, then run it
  assert(SDL_SetClipboardText("echo pasted-$((9*9))") == true);
  t.Key(SDLK_V, SDL_KMOD_CTRL | SDL_KMOD_SHIFT);
  t.Key(SDLK_RETURN);
  assert(_Shows(t, term, "pasted-81"));
}
REGISTER_TEST(test_app_terminal_copy_and_paste_keys);

// Ctrl+F opens the find bar, typing searches, Enter steps to the next match, Escape closes it.
void test_app_terminal_find_by_keys()
{
  TestApp t;
  TerminalUI &term = _OpenShell(t);
  _Run(t, "echo needle-$((1+1))");
  assert(_Shows(t, term, "needle-2"));

  t.Key(SDLK_F, SDL_KMOD_CTRL);
  assert(term.search_open);
  t.Type("needle");
  assert(term.search_query == "needle");
  // The typed command and its output both hold the word
  assert(term.search_matches.size() >= 2);
  assert(term.search_selected_match == 0);

  t.Key(SDLK_RETURN);
  assert(term.search_selected_match == 1);
  t.Key(SDLK_RETURN, SDL_KMOD_SHIFT);
  assert(term.search_selected_match == 0);

  t.Key(SDLK_ESCAPE);
  assert(!term.search_open);
}
REGISTER_TEST(test_app_terminal_find_by_keys);

// Terminals are tabs of the window: new ones are added and focused, the split
// shows two of them, and closing one drops it from the list.
void test_app_terminal_tabs_split_and_close()
{
  TestApp t;
  TerminalUI &first = _OpenShell(t);
  RedactorWindow &w = t.Window();
  size_t start = w.terminals.size(); // the app may open a terminal of its own

  assert(t.Command("workbench.action.newTerminal"));
  assert(w.terminals.size() == start + 1);
  TerminalUI *added = w.terminals.back().get();
  assert(added != &first);
  assert(w.GetActiveTerminal() == added);


  assert(t.Command("workbench.action.splitTerminal"));
  assert(w.split_terminal);
  assert(w.GetLeftTerminal() != nullptr && w.GetRightTerminal() != nullptr);
  assert(w.GetLeftTerminal() != w.GetRightTerminal());

  assert(t.Command("workbench.action.splitTerminal"));
  assert(!w.split_terminal);

  w.FocusTerminal(&first);
  assert(w.GetActiveTerminal() == &first);
  assert(t.Command("workbench.action.closeTerminal"));
  assert(w.terminals.size() == start);
  assert(w.GetActiveTerminal() != &first);
}
REGISTER_TEST(test_app_terminal_tabs_split_and_close);

// Shell integration through a real shell: OSC 52 puts text on the
// clipboard; a tab in the background still reads its shell, so its
// notification (OSC 777) shows as a toast; OSC 7 sends a new tab to the
// shell's directory, unless it names another host.
void test_app_terminal_shell_integration()
{
  TestApp t;
  TerminalUI &first = _OpenShell(t);
  RedactorWindow &w = t.Window();
  assert(SDL_SetClipboardText("") == true);
  _Run(t, "printf '\\033]52;c;%s\\007' \"$(printf clip-me | base64)\"");
  assert(t.FramesUntil([&] { return _Clipboard() == "clip-me"; }, 2000));

  _Run(t, "sleep 0.3; printf '\\033]777;notify;Build;done\\007'");
  std::filesystem::path dir = t.workspace / "sub dir";
  std::filesystem::create_directories(dir);
  std::string encoded;
  for (char ch : dir.string()) encoded += ch == ' ' ? std::string("%20") : std::string(1, ch);
  first.OnRemoteOutput("\x1b]7;file://localhost" + encoded + "\x07");
  assert(t.Command("workbench.action.newTerminal"));
  TerminalUI *second = w.GetActiveTerminal();
  assert(second && second != &first && second->cwd == dir.string());
  assert(t.FramesUntil([&] {
    return !w.toasts.toasts.empty() && w.toasts.toasts.back().text == "Build: done";
  }, 2000));
  // Clicking it goes back to that tab
  w.toasts.toasts.back().on_click();
  assert(w.GetActiveTerminal() == &first);

  first.OnRemoteOutput("\x1b]7;file://elsewhere.example" + encoded + "\x07");
  assert(t.Command("workbench.action.newTerminal"));
  assert(w.GetActiveTerminal()->cwd != dir.string());
}
REGISTER_TEST(test_app_terminal_shell_integration);

// Backspace (DEL) erases the character before it in a real shell.
void test_app_terminal_backspace_erases()
{
  TestApp t;
  TerminalUI &term = _OpenShell(t);
  t.Type("echo bs-$((2+3))X");
  t.Key(SDLK_BACKSPACE);
  t.Type("Y");
  t.Key(SDLK_RETURN);
  assert(_Shows(t, term, "bs-5Y"));
  assert(_Screen(term).find("bs-5XY") == std::string::npos);
}
REGISTER_TEST(test_app_terminal_backspace_erases);

// A remote terminal's output and exit come on RemoteClient's socket thread.
// They wait for the main loop: the terminal only changes inside a frame.
void test_app_remote_terminal_events_wait_for_the_frame()
{
  RemoteClient client; // never connected: the terminal only needs a session id
  TestApp t;
  RedactorWindow &w = t.Window();
  w.terminals.push_back(Box<TerminalUI>::Make(&client, "remote-1", TermColorscheme{}, 80, 24));
  TerminalUI &term = *w.terminals.back();

  std::thread socket_thread([&] {
    t.app->PostRemoteTermOutput("remote-1", "HELLO");
    t.app->PostRemoteTermOutput("other", "NOT MINE");
    t.app->PostRemoteTermExit("remote-1", 3);
  });
  socket_thread.join();
  assert(_Screen(term).find("HELLO") == std::string::npos);
  assert(!term.is_process_exited);

  t.Frames(1);
  assert(_Screen(term).find("HELLO") != std::string::npos);
  assert(_Screen(term).find("NOT MINE") == std::string::npos);
  assert(term.is_process_exited && term.exit_code == 3);
  assert(t.app->main_inbox.Pending() == 0);

  w.terminals.pop_back();
}
REGISTER_TEST(test_app_remote_terminal_events_wait_for_the_frame);
