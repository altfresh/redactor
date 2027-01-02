// Terminals in split panes, and the --desktop window made of them
// (test_app.hpp), running a plain sh.
#include "test_app.hpp"
#include "Redactor/TerminalTab.hpp"
#include "UI/Theme.hpp"

namespace {

std::string _Screen(TerminalUI &term)
{
  std::string text;
  for (const VtWindow::Cell &cell : term.m_vt.screen) text += cell.rune < 128 && cell.rune ? (char)cell.rune : ' ';
  return text;
}

bool _Shows(TestApp &t, TerminalUI &term, const std::string &text)
{
  bool shown = t.FramesUntil([&] { return _Screen(term).find(text) != std::string::npos; }, 1000);
  if (!shown) printf("no \"%s\" on screen (%dx%d):\n%s\n", text.c_str(), term.m_vt.screen_size.x, term.m_vt.screen_size.y, _Screen(term).c_str());
  return shown;
}

// Typed text, after a key press as real typing has: text right after a
// shortcut counts as the shortcut's own, and is dropped.
void _Type(TestApp &t, const std::string &text)
{
  t.Key(SDLK_LSHIFT);
  t.Type(text);
}

void _Run(TestApp &t, const std::string &line)
{
  _Type(t, line);
  t.Key(SDLK_RETURN);
}

// Ends the shell, focused or not. (Not a paste: with bracketed paste on, its
// newline wouldn't run it.)
void _Exit(TerminalUI &term)
{
  std::string keys = "exit\r";
  term.Write({(U8 *)keys.data(), keys.size()});
}

void _UseSh()
{
  if (!std::filesystem::exists("/bin/sh")) TestSkip("no /bin/sh");
  TestApp::UserConfig("terminal_cmd = [\"/bin/sh\"]");
}

constexpr SDL_Keymod CTRL_SHIFT = SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT;
constexpr SDL_Keymod CTRL_ALT = SDL_KMOD_LCTRL | SDL_KMOD_LALT;

} // namespace

// Two shells side by side: each gets its own typing, and the keys move
// between them and close them.
void test_app_pane_terminals_split_type_and_close()
{
  _UseSh();
  TestApp t({{"a.txt", "file text\n"}}, "a.txt");
  RedactorWindow &w = t.Window();
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->file_target.is_file; }));
  Editor *file = t.ActiveEditor();

  t.Key(SDLK_RETURN, CTRL_ALT);
  TerminalUI *first = w.PaneTerminal();
  assert(first && w.dock.LeafCount() == 2 && w.TerminalHasKeys() && !w.EditorHasKeys());
  t.Key(SDLK_RETURN, CTRL_ALT | SDL_KMOD_LSHIFT);
  TerminalUI *second = w.PaneTerminal();
  assert(second && second != first && w.dock.LeafCount() == 3);

  _Run(t, "echo two-$((1+1))");
  assert(_Shows(t, *second, "two-2"));
  t.Key(SDLK_LEFT, CTRL_SHIFT);
  assert(w.PaneTerminal() == first && first->is_focused && !second->is_focused);
  _Run(t, "echo one-$((1+0))");
  assert(_Shows(t, *first, "one-1"));
  assert(_Screen(*second).find("one-1") == std::string::npos);

  // Nothing typed reached the file, and saving a shell does nothing.
  assert(TestApp::Text(*file) == "file text\n");
  t.Command("workbench.action.saveFile");
  assert(w.PaneTerminal() == first);

  // On to the file's pane: typing edits it.
  t.Key(SDLK_LEFT, CTRL_SHIFT);
  assert(t.ActiveEditor() == file && w.EditorHasKeys());
  _Type(t, "x");
  assert(TestApp::Text(*file) == "xfile text\n");

  // A shell that exits in the background takes its pane, not the focus.
  _Exit(*second);
  assert(t.FramesUntil([&] { return w.dock.LeafCount() == 2; }, 2000));
  assert(t.ActiveEditor() == file);

  assert(t.Command("workbench.action.focusNextSplit"));
  assert(w.PaneTerminal() == first);
  t.Key(SDLK_W, CTRL_SHIFT);
  t.Frames(2);
  assert(w.dock.LeafCount() == 1 && t.ActiveEditor() == file);
}
REGISTER_TEST(test_app_pane_terminals_split_type_and_close);

// A click moves the keyboard between the panel's terminal and a pane's.
void test_app_pane_terminal_and_panel_share_keyboard()
{
  _UseSh();
  TestApp t;
  RedactorWindow &w = t.Window();
  assert(t.Command("terminal.action.openInEditorArea", 3));
  TerminalUI *pane = w.PaneTerminal();
  assert(pane);
  w.FocusTerminal(w.GetActiveTerminal());
  t.Frames(3);
  TerminalUI *panel = w.GetActiveTerminal();
  assert(w.PanelTerminalHasKeys() && panel->is_focused && !pane->is_focused);

  t.Click(pane->m_viewport.x + pane->m_viewport.w / 2, pane->m_viewport.y + pane->m_viewport.h / 2);
  t.Frames(2);
  assert(w.PaneTerminalHasKeys() && pane->is_focused && !panel->is_focused);
  _Run(t, "echo pane-$((3*3))");
  assert(_Shows(t, *pane, "pane-9"));
  assert(_Screen(*panel).find("pane-9") == std::string::npos);

  t.Click(panel->m_viewport.x + panel->m_viewport.w / 2, panel->m_viewport.y + panel->m_viewport.h / 2);
  t.Frames(2);
  assert(w.PanelTerminalHasKeys() && !pane->is_focused);
}
REGISTER_TEST(test_app_pane_terminal_and_panel_share_keyboard);

// No shell runs on without a tab: closing a split closes its shells, and a
// restored session keeps the running ones. Focusing one goes to its pane.
void test_app_pane_terminals_are_never_orphaned()
{
  _UseSh();
  TestApp t({{"a.txt", "text\n"}}, "a.txt");
  RedactorWindow &w = t.Window();
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->file_target.is_file; }));
  Editor *file = t.ActiveEditor();
  size_t editors = t.app->editor_controller.editors.size();
  Sessions::SessionData session = CaptureSession(w, "s");

  t.Key(SDLK_RETURN, CTRL_ALT);
  TerminalUI *shell = w.PaneTerminal();
  assert(shell && t.Command("workbench.action.focusPrevSplit") && t.ActiveEditor() == file);
  bool panel = w.layout.show_term;
  w.FocusTerminal(shell);
  t.Frames(2);
  assert(w.PaneTerminal() == shell && shell->is_focused && w.layout.show_term == panel);

  assert(RestoreSession(w, session));
  t.Frames(2);
  auto all = w.AllTerminals();
  assert(std::any_of(all.begin(), all.end(), [&](Box<TerminalUI> *b) { return b->get() == shell; }));
  w.FocusTerminal(shell);
  assert(w.PaneTerminal() == shell);
  _Run(t, "echo still-$((5+5))");
  assert(_Shows(t, *shell, "still-10"));

  t.Key(SDLK_RETURN, CTRL_ALT);
  assert(w.dock.LeafCount() == 2 && t.app->editor_controller.editors.size() == editors + 2);
  assert(t.Command("workbench.action.closeActiveSplit", 2));
  assert(w.dock.LeafCount() == 1 && t.app->editor_controller.editors.size() == editors + 1);
}
REGISTER_TEST(test_app_pane_terminals_are_never_orphaned);

void test_app_desktop_mode()
{
  _UseSh();
  TestApp t({{"a.txt", "text\n"}}, "", {"--desktop"});
  RedactorWindow &w = t.Window();
  t.Frames(3);
  assert(t.app->desktop_mode);
  // The folder is where shells start; its tree isn't read until it's opened.
  assert(!w.file_tree.has_value() && GetProjectRoot(w) == t.workspace.string());
  assert(SDL_GetWindowFlags(w.sdl_window) & SDL_WINDOW_FULLSCREEN);
  // Home fills the window: no shell, no panel, no sidebar, no title bar.
  assert(!t.ActiveEditor() && w.AllTerminals().empty() && !w.layout.show_term && !w.layout.show_sidebar);
  assert(w.titlebar_hash == 0);
  // Its button opens a shell in the same pane, ready to type in.
  Rect button = {};
  for (const GfxCmd &cmd : w.gfx_buffer.commands) {
    if (cmd.type == GfxCmd::Type::TEXT && cmd.text == "New Terminal") button = cmd.rect;
  }
  assert(button.h > 0);
  t.Click(button.x + 4, button.y + button.h / 2);
  t.Frames(2);
  TerminalUI *term = w.PaneTerminal();
  assert(term && w.terminals.empty() && w.dock.LeafCount() == 1 && w.PaneTerminalHasKeys());
  _Run(t, "pwd; echo up-$((40+2))");
  assert(_Shows(t, *term, "up-42"));
  assert(_Screen(*term).find(t.workspace.filename().string()) != std::string::npos);

  // New terminals are tabs of the pane; the panel opens when asked for.
  t.Key(SDLK_T, CTRL_SHIFT);
  assert(w.dock.GetActiveLeaf()->tabs.size() == 2 && w.PaneTerminal() != term && w.terminals.empty());
  assert(t.Command("workbench.action.toggleTerminal"));
  assert(w.layout.show_term && w.terminals.size() == 1);
  assert(t.Command("workbench.action.toggleTerminal"));

  // The last shell's exit leaves Home, where a shell can be opened again.
  for (TerminalUI *shell : {w.PaneTerminal(), term}) {
    _Exit(*shell);
    size_t tabs = w.dock.GetActiveLeaf()->tabs.size();
    assert(t.FramesUntil([&] { return w.dock.GetActiveLeaf()->tabs.size() == tabs - 1; }, 2000));
  }
  assert(!t.ActiveEditor());
  t.Key(SDLK_RETURN, CTRL_ALT);
  assert(w.PaneTerminal() && w.dock.LeafCount() == 1);

  std::string dir = t.workspace.string();
  w.open_file_que.Send({(U8 *)dir.data(), dir.size()});
  assert(t.FramesUntil([&] { return w.file_tree.has_value(); }) && GetProjectRoot(w) == dir);

  t.Command("workbench.action.closeWindow", 2);
  assert(t.app->windows.empty() || w.pending_close);
}
REGISTER_TEST(test_app_desktop_mode);

void test_theme_hacker()
{
  Config config;
  config.SetTheme("hacker");
  assert(GetUiTheme() == UiTheme::HACKER);
  // It defines every color the dark theme does.
  auto hacker = Config::ThemeColors("hacker");
  for (const auto &[key, color] : Config::ThemeColors("dark")) assert(hacker.count(key));
  auto green = [](Rgba c) { return (int)(c >> 16 & 0xFF); };
  auto red = [](Rgba c) { return (int)(c >> 24 & 0xFF); };
  int last = -1;
  for (Rgba v = 0; v <= 0xFF; v++) {
    Rgba c = Th(v << 24 | v << 16 | v << 8 | 0x80);
    assert((c & 0xFF) == 0x80 && green(c) >= last && (v < 8 || green(c) > red(c)));
    last = green(c);
  }
  assert(Th(0xFF6666FF) == 0xFF6666FF);  // an error stays red
  config.SetTheme("dark");
  assert(Th(0x333333FF) == 0x333333FF);
}
REGISTER_TEST(test_theme_hacker);
