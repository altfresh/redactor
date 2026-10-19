// The real app and window, driven headlessly (see test_app.hpp): what a user
// does, through the same event routing and main loop the app runs.
#include "test_app.hpp"
#include "test_git_repo.hpp"
#include "Services/Command.hpp"

#include <set>

namespace {

// Opens notes.txt and waits for its editor.
Editor *_OpenNotes(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *editor = t.ActiveEditor();
  assert(editor->file_target.is_file);
  assert(std::filesystem::path(editor->file_target.filename).filename() == "notes.txt");
  return editor;
}

SDL_Event _WindowEvent(TestApp &t, SDL_EventType type, size_t window = 0)
{
  SDL_Event e{};
  e.type = type;
  e.window.windowID = t.WindowID(window);
  return e;
}

// Distinct colours in a surface's pixels: a blank frame has one.
size_t _Colours(SDL_Surface *s)
{
  std::set<Uint32> seen;
  for (int y = 0; y < s->h; y += 4) {
    const Uint32 *row = (const Uint32 *)((const Uint8 *)s->pixels + y * s->pitch);
    for (int x = 0; x < s->w; x += 4) seen.insert(row[x]);
  }
  return seen.size();
}

// How many pixels differ between two same-sized surfaces.
size_t _PixelsChanged(SDL_Surface *a, SDL_Surface *b)
{
  assert(a->w == b->w && a->h == b->h);
  size_t changed = 0;
  for (int y = 0; y < a->h; y++) {
    const Uint32 *ra = (const Uint32 *)((const Uint8 *)a->pixels + y * a->pitch);
    const Uint32 *rb = (const Uint32 *)((const Uint8 *)b->pixels + y * b->pitch);
    for (int x = 0; x < a->w; x++) changed += ra[x] != rb[x];
  }
  return changed;
}

} // namespace

void test_app_opens_types_and_saves()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  assert(TestApp::Text(*editor) == "hello\n");
  assert(!editor->is_dirty);

  t.Type("abc ");
  assert(TestApp::Text(*editor) == "abc hello\n");
  assert(editor->is_dirty);
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == "hello\n");

  assert(t.Command("workbench.action.saveFile"));
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == "abc hello\n");
  assert(!editor->is_dirty);
}
REGISTER_TEST(test_app_opens_types_and_saves);

void test_app_undo_redo()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  t.Type("abc");
  assert(TestApp::Text(*editor) == "abchello\n");
  assert(t.Command("editor.action.undo"));
  assert(TestApp::Text(*editor) == "hello\n");
  assert(t.Command("editor.action.redo"));
  assert(TestApp::Text(*editor) == "abchello\n");
}
REGISTER_TEST(test_app_undo_redo);

// A command's default shortcut, pressed on the keyboard, runs it.
void test_app_shortcut_runs_command()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  _OpenNotes(t);
  bool minimap = t.Window().minimap.show;
  t.Key(SDLK_M, SDL_KMOD_CTRL);
  assert(t.Window().minimap.show != minimap);
  t.Key(SDLK_M, SDL_KMOD_CTRL);
  assert(t.Window().minimap.show == minimap);

  // The key that ran a shortcut doesn't type its character as well.
  Editor *editor = t.ActiveEditor();
  t.Key(SDLK_B, SDL_KMOD_CTRL);
  t.Type("b");
  assert(TestApp::Text(*editor) == "hello\n");
  t.Type("x");
  assert(TestApp::Text(*editor) == "xhello\n");
}
REGISTER_TEST(test_app_shortcut_runs_command);

// A modifier tapped on the on-screen accessory bar applies to the next key
// only.
void test_app_accessory_bar_latches_modifier_once()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  _OpenNotes(t);
  assert(t.Command("workbench.action.toggleAccessoryBar"));
  assert(t.Window().show_accessory_bar);

  bool minimap = t.Window().minimap.show;
  t.Window().accessory_ctrl_latched = true;
  t.Key(SDLK_M);  // Ctrl+M
  assert(t.Window().minimap.show != minimap);
  assert(!t.Window().accessory_ctrl_latched);
  t.Key(SDLK_M);  // a plain M again
  assert(t.Window().minimap.show != minimap);
}
REGISTER_TEST(test_app_accessory_bar_latches_modifier_once);

// SEL keeps Shift on for the accessory navigation keys, so arrows and HOME
// extend the selection without a hardware keyboard.
void test_app_accessory_sel_extends_selection()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  t.Window().accessory_shift_sticky = true;

  t.Window().HandleAccessoryKey(SDLK_RIGHT);
  t.Window().HandleAccessoryKey(SDLK_RIGHT);
  assert(editor->cursor_b.column == 0);
  assert(editor->cursor_a.column == 2);

  t.Window().accessory_shift_sticky = false;
  t.Window().HandleAccessoryKey(SDLK_LEFT);
  assert(editor->cursor_a.column == 1);
  assert(editor->cursor_b.column == 1);
}
REGISTER_TEST(test_app_accessory_sel_extends_selection);

void test_app_close_one_of_two_windows()
{
  TestApp t;
  t.Frames(2);
  t.app->CreateWindow("second", 800, 600);
  t.Frames(2);
  assert(t.app->windows.size() == 2);
  RedactorWindow *first = &t.Window(0);

  t.Send(_WindowEvent(t, SDL_EVENT_WINDOW_CLOSE_REQUESTED, 1));
  assert(t.Frames(1) == SDL_APP_CONTINUE);
  assert(t.app->windows.size() == 1);
  assert(&t.Window(0) == first);
  assert(t.Frames(3) == SDL_APP_CONTINUE);
}
REGISTER_TEST(test_app_close_one_of_two_windows);

// Quitting with more than one window open: each window's destructor looks at
// the others (for tabs they share), so none may see one already freed.
void test_app_quits_with_two_windows()
{
  {
    TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
    _OpenNotes(t);
    t.app->CreateWindow("second", 800, 600);
    t.Frames(2);
    assert(t.app->windows.size() == 2);
  }  // the app goes, with both windows
}
REGISTER_TEST(test_app_quits_with_two_windows);

// Git works in a window's open folder, and in none when no folder is open
// (not in the folder the app was started from).
void test_app_git_needs_an_open_folder()
{
  TestApp t;
  RedactorWindow *folderless = t.app->CreateWindow("second", 800, 600);
  t.Frames(2);
  GitHost &git = t.app->ext_host.git;
  assert(git.cwd_of(&t.Window(0)) == t.workspace.string());
  assert(git.cwd_of(folderless).empty());

  // The Source Control panel there says so, rather than show some other repository.
  CommandContext ctx(*folderless);
  assert(t.app->commands.Execute("git.openSidebar", ctx));
  auto says = [](const DeclarativeWidget &w, const std::string &text, auto &&self) -> bool {
    if (w.text == text) return true;
    for (const DeclarativeWidget &child : w.children) {
      if (self(child, text, self)) return true;
    }
    return false;
  };
  assert(t.FramesUntil([&] {
    const ExtHost::PanelState &panel = t.app->ext_host.panels["git/git"];
    return panel.has_root && says(panel.root, "No folder is open", says);
  }));
  // Quietly: it's a state, not an error to pop up at each refresh.
  t.Frames(5);
  for (const auto &window : t.app->windows) {
    for (const Toast &toast : window->toasts.toasts) assert(toast.level != Toast::Level::FAILED);
  }
}
REGISTER_TEST(test_app_git_needs_an_open_folder);

void test_app_close_last_window_ends_loop()
{
  TestApp t;
  t.Frames(2);
  t.Send(_WindowEvent(t, SDL_EVENT_WINDOW_CLOSE_REQUESTED));
  assert(t.Frames(1) == SDL_APP_SUCCESS);
  assert(t.app->windows.empty());
}
REGISTER_TEST(test_app_close_last_window_ends_loop);

void test_app_close_with_unsaved_changes_asks_first()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  _OpenNotes(t);
  t.Type("x");

  t.Send(_WindowEvent(t, SDL_EVENT_WINDOW_CLOSE_REQUESTED));
  assert(t.Frames(3) == SDL_APP_CONTINUE);
  assert(t.app->windows.size() == 1);
  assert(t.Window().unsaved.changes && t.Window().unsaved.closing_window);
  assert(t.Window().popup_nav.selected == 1);  // "No" by default: a stray Enter keeps the work
  assert(!t.Window().pending_close);
}
REGISTER_TEST(test_app_close_with_unsaved_changes_asks_first);

void test_app_quit_event_ends_loop()
{
  TestApp t;
  t.Frames(2);
  SDL_Event quit{};
  quit.type = SDL_EVENT_QUIT;
  t.Send(quit);
  assert(t.app->quit);
  assert(t.Frames(1) == SDL_APP_SUCCESS);
}
REGISTER_TEST(test_app_quit_event_ends_loop);

// A file dropped on the editor opens in a tab.
void test_app_dropped_file_opens()
{
  TestApp t({{"notes.txt", "hello\n"}, {"other.txt", "dropped\n"}}, "notes.txt");
  _OpenNotes(t);
  std::string path = (t.workspace / "other.txt").string();
  SDL_Event drop{};
  drop.type = SDL_EVENT_DROP_FILE;
  drop.drop.windowID = t.WindowID();
  drop.drop.x = 900;
  drop.drop.y = 400;
  drop.drop.data = path.c_str();
  t.Send(drop);
  assert(t.FramesUntil([&] {
    Editor *e = t.ActiveEditor();
    return e && e->file_target.filename == path;
  }));
  assert(TestApp::Text(*t.ActiveEditor()) == "dropped\n");
}
REGISTER_TEST(test_app_dropped_file_opens);

// Every main view opens and draws without bringing the app down, one after
// another in the same window.
void test_app_views_open_and_draw()
{
  TestApp t({{"notes.txt", "hello\n"},
             {"README.md", "# Title\n\nSome *text*.\n\n| a | b |\n|---|---|\n| 1 | 2 |\n"},
             {"data.csv", "name,count\nalpha,1\nbeta,2\n"}},
            "notes.txt");
  _OpenNotes(t);
  const char *commands[] = {
    "workbench.action.openSettings",
    "workbench.action.openKeybindings",
    "workbench.action.openHome",
    "workbench.action.toggleSidebar",
    "workbench.action.toggleSidebar",
    "workbench.action.splitEditorRight",
    "workbench.action.commandPalette",
    "workbench.action.searchInFiles",
    "workbench.action.toggleTerminal",
    "git.openSidebar",
    "workbench.action.newFile",
  };
  for (const char *id : commands) {
    printf("command %s\n", id);
    assert(t.Command(id));
    assert(t.Frames(3) == SDL_APP_CONTINUE);
    t.Key(SDLK_ESCAPE);
  }
  for (const char *file : {"README.md", "data.csv"}) {
    printf("open %s\n", file);
    std::string path = (t.workspace / file).string();
    OpenFile(t.Window(), path);
    assert(t.FramesUntil([&] {
      Editor *e = t.ActiveEditor();
      return e && e->file_target.filename == path;
    }));
    assert(t.Frames(3) == SDL_APP_CONTINUE);
  }
  SDL_Surface *shot = t.Screenshot();
  assert(_Colours(shot) > 8);
  SDL_DestroySurface(shot);
}
REGISTER_TEST(test_app_views_open_and_draw);

// Every registered command, run from the palette against a real window with
// a file open in a git repository, then a few frames drawn: none may bring
// the app down. Left out: what reaches outside the machine or the test
// (agents and LLMs over the network, GitHub, git's push/pull/fetch, a
// debugger) and what ends the app. Native file dialogs are off in TestApp, so
// those commands show the built-in picker.
// Split in shards that run side by side: every `shards`th command from `shard`.
static void _RunEveryCommand(size_t shard, size_t shards)
{
  TestApp t({{"notes.txt", "hello\nworld\n"}, {"README.md", "# Title\n"}}, "notes.txt");
  TestGit(t.workspace, "init -q -b main");
  TestGit(t.workspace, "add -A");
  TestGit(t.workspace, "commit -q -m init");
  _OpenNotes(t);
  t.Type("an uncommitted change ");
  auto skipped = [](std::string_view id) {
    for (std::string_view prefix : {"agent.", "ai.", "llm.", "claude.", "githubIssues.", "pr.", "prStack.",
                                    "workbench.action.debug.start", "workbench.action.debug.restart"}) {
      if (id.starts_with(prefix)) return true;
    }
    for (std::string_view exact : {"editor.action.aiEdit", "workbench.action.aiSearch", "workbench.action.exit",
                                   "workbench.action.closeWindow", "git.push", "git.pull", "git.fetch"}) {
      if (id == exact) return true;
    }
    return false;
  };
  std::vector<std::string> ids;
  for (const Command &c : t.app->commands.GetAll()) {
    if (!skipped(c.id)) ids.push_back(c.id);
  }
  assert(ids.size() > 100);
  for (size_t i = shard; i < ids.size(); i += shards) {
    printf("command %s\n", ids[i].c_str());
    t.Command(ids[i]);
    assert(t.Frames(3) == SDL_APP_CONTINUE);
    t.Key(SDLK_ESCAPE);
  }
  assert(!t.app->windows.empty());
}
void test_app_every_command_runs_0() { _RunEveryCommand(0, 6); }
void test_app_every_command_runs_1() { _RunEveryCommand(1, 6); }
void test_app_every_command_runs_2() { _RunEveryCommand(2, 6); }
void test_app_every_command_runs_3() { _RunEveryCommand(3, 6); }
void test_app_every_command_runs_4() { _RunEveryCommand(4, 6); }
void test_app_every_command_runs_5() { _RunEveryCommand(5, 6); }
REGISTER_TEST(test_app_every_command_runs_0);
REGISTER_TEST(test_app_every_command_runs_1);
REGISTER_TEST(test_app_every_command_runs_2);
REGISTER_TEST(test_app_every_command_runs_3);
REGISTER_TEST(test_app_every_command_runs_4);
REGISTER_TEST(test_app_every_command_runs_5);

// The window draws: a real frame isn't blank, and typing changes the pixels.
void test_app_renders_frames()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  _OpenNotes(t);
  t.Frames(2);
  SDL_Surface *before = t.Screenshot();
  assert(before->w > 0 && before->h > 0);
  assert(_Colours(before) > 8);

  t.Type("Some typed words");
  t.Frames(2);
  SDL_Surface *after = t.Screenshot();
  assert(_PixelsChanged(before, after) > 50);
  SDL_DestroySurface(before);
  SDL_DestroySurface(after);
}
REGISTER_TEST(test_app_renders_frames);
