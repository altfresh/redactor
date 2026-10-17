// The terminal panel on a real window (test_app.hpp), running a plain sh.
#include "test_app.hpp"
#include "Terminal/TerminalUI.hpp"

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
