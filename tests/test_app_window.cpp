// The real app and window, driven headlessly (see test_app.hpp): what a user
// does, through the same event routing and main loop the app runs.
#include "test_app.hpp"
#include "test_git_repo.hpp"
#include "Ext/LuaRunner.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Services/Command.hpp"

#include <atomic>
#include <cmath>
#include <set>
#include <thread>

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

// A left-button press at (x0, y0), a move to (x1, y1), a release there: a drag.
void _Drag(TestApp &t, F32 x0, F32 y0, F32 x1, F32 y1)
{
  SDL_Event down{};
  down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  down.button.windowID = t.WindowID();
  down.button.button = SDL_BUTTON_LEFT;
  down.button.down = true;
  down.button.clicks = 1;
  down.button.x = x0;
  down.button.y = y0;
  t.Send(down);
  t.Frames(1);

  SDL_Event move{};
  move.type = SDL_EVENT_MOUSE_MOTION;
  move.motion.windowID = t.WindowID();
  move.motion.state = SDL_BUTTON_LMASK;
  move.motion.x = x1;
  move.motion.y = y1;
  t.Send(move);
  t.Frames(1);

  SDL_Event up = down;
  up.type = SDL_EVENT_MOUSE_BUTTON_UP;
  up.button.down = false;
  up.button.x = x1;
  up.button.y = y1;
  t.Send(up);
  t.Frames(1);
}

// A press and release of `button` at (x, y), with no pointer move first.
void _Press(TestApp &t, F32 x, F32 y, Uint8 button)
{
  for (bool down : {true, false}) {
    SDL_Event e{};
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.windowID = t.WindowID();
    e.button.button = button;
    e.button.down = down;
    e.button.clicks = 1;
    e.button.x = x;
    e.button.y = y;
    t.Send(e);
  }
  t.Frames(1);
}

// One wheel notch (`steps` > 0 up) at (x, y) with `mod` held, as the wheel and the keyboard would deliver it.
void _Wheel(TestApp &t, F32 x, F32 y, F32 steps, SDL_Keymod mod)
{
  SDL_SetModState(mod);
  SDL_Event e{};
  e.type = SDL_EVENT_MOUSE_WHEEL;
  e.wheel.windowID = t.WindowID();
  e.wheel.x = 0;
  e.wheel.y = steps;
  e.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
  e.wheel.mouse_x = x;
  e.wheel.mouse_y = y;
  t.Send(e);
  SDL_SetModState(SDL_KMOD_NONE);
  t.Frames(1);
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

// Two fingers on the text scroll it; the first finger's emulated mouse drag
// must not select while they do.
void test_app_two_finger_drag_scrolls_text()
{
  std::string text;
  for (int i = 0; i < 300; i++) text += "line " + std::to_string(i) + "\n";
  TestApp t({{"notes.txt", text}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  t.Frames(3);
  assert(editor->rect.w > 0 && editor->rect.h > 0);

  int win_w = 0, win_h = 0;
  SDL_GetWindowSize(t.Window().sdl_window, &win_w, &win_h);
  F32 scale = t.Window().pixel_ratio;
  auto Finger = [&](SDL_EventType type, SDL_FingerID id, F32 px, F32 py, F32 pdy) {
    SDL_Event e{};
    e.type = type;
    e.tfinger.fingerID = id;
    e.tfinger.x = px / (win_w * scale);
    e.tfinger.y = py / (win_h * scale);
    e.tfinger.dy = pdy / (win_h * scale);
    t.Send(e);
  };

  F32 cx = editor->rect.x + editor->rect.w / 2;
  F32 cy = editor->rect.y + editor->rect.h / 2;
  Finger(SDL_EVENT_FINGER_DOWN, 1, cx, cy, 0);
  Finger(SDL_EVENT_FINGER_DOWN, 2, cx + 20, cy, 0);
  BufferCurs before = editor->cursor_b;
  // Both fingers move 40px up: the text scrolls down by 40px.
  Finger(SDL_EVENT_FINGER_MOTION, 1, cx, cy - 40, -40);
  Finger(SDL_EVENT_FINGER_MOTION, 2, cx + 20, cy - 40, -40);
  SDL_Event mouse{};
  mouse.type = SDL_EVENT_MOUSE_MOTION;
  mouse.motion.windowID = t.WindowID();
  mouse.motion.state = SDL_BUTTON_LMASK;
  mouse.motion.x = cx;
  mouse.motion.y = cy - 60;
  t.Send(mouse);
  assert(std::abs(editor->target_scroll - 40.0f) < 1.0f);
  assert(editor->cursor_b.line == before.line && editor->cursor_b.column == before.column);

  Finger(SDL_EVENT_FINGER_UP, 1, cx, cy - 40, 0);
  Finger(SDL_EVENT_FINGER_UP, 2, cx + 20, cy - 40, 0);
  assert(t.Window().touch_fingers.empty());
}
REGISTER_TEST(test_app_two_finger_drag_scrolls_text);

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

static void _DropPath(TestApp &t, const std::string &path)
{
  SDL_Event drop{};
  drop.type = SDL_EVENT_DROP_FILE;
  drop.drop.windowID = t.WindowID();
  drop.drop.x = 900;
  drop.drop.y = 400;
  drop.drop.data = path.c_str();
  t.Send(drop);
  t.Frames(3);
}

// A folder dropped on the window is not opened as a file: it becomes the
// project folder, and no tab is added.
void test_app_dropped_folder_becomes_project()
{
  TestApp t({{"notes.txt", "hello\n"}, {"sub/inner.txt", "inner\n"}}, "notes.txt");
  _OpenNotes(t);
  size_t editors = t.app->editor_controller.editors.size();
  std::string dir = (t.workspace / "sub").string();
  _DropPath(t, dir);
  assert(t.FramesUntil([&] { return std::filesystem::equivalent(GetProjectRoot(t.Window()), dir); }));
  assert(t.app->editor_controller.editors.size() == editors);
}
REGISTER_TEST(test_app_dropped_folder_becomes_project);

// A path that doesn't exist doesn't crash and leaves the project alone.
void test_app_dropped_missing_path_is_harmless()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  _OpenNotes(t);
  std::string project = GetProjectRoot(t.Window());
  std::string missing = (t.workspace / "nope" / "gone.txt").string();
  _DropPath(t, missing);
  assert(GetProjectRoot(t.Window()) == project);
  assert(!std::filesystem::exists(missing));
  assert(t.Frames(2) == SDL_APP_CONTINUE);
}
REGISTER_TEST(test_app_dropped_missing_path_is_harmless);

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

// Ctrl+P opens the file switcher: typing a name and Enter opens that file;
// Escape closes it and opens nothing.
void test_app_quick_open_by_keyboard()
{
  TestApp t({{"notes.txt", "hello\n"}, {"other.txt", "dropped\n"}}, "notes.txt");
  _OpenNotes(t);
  t.Key(SDLK_P, SDL_KMOD_CTRL);
  assert(t.Window().file_switcher.open);
  t.Key(SDLK_LSHIFT);  // a key press that is no shortcut: text after a shortcut is dropped
  t.Type("other");
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] {
    Editor *e = t.ActiveEditor();
    return e && std::filesystem::path(e->file_target.filename).filename() == "other.txt";
  }));
  assert(TestApp::Text(*t.ActiveEditor()) == "dropped\n");

  t.Key(SDLK_P, SDL_KMOD_CTRL);
  t.Key(SDLK_LSHIFT);
  t.Type("notes");
  t.Key(SDLK_ESCAPE);
  assert(!t.Window().file_switcher.open);
  assert(std::filesystem::path(t.ActiveEditor()->file_target.filename).filename() == "other.txt");
}
REGISTER_TEST(test_app_quick_open_by_keyboard);

// Ctrl+Shift+P opens the command palette; typing a command's name and Enter runs it.
void test_app_command_palette_runs_typed_command()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  _OpenNotes(t);
  bool minimap = t.Window().minimap.show;
  t.Key(SDLK_P, SDL_KMOD_CTRL | SDL_KMOD_SHIFT);
  assert(t.Window().action_menu.open);
  t.Key(SDLK_LSHIFT);
  t.Type("toggle minimap");
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return t.Window().minimap.show != minimap; }));
  assert(!t.Window().action_menu.open);
}
REGISTER_TEST(test_app_command_palette_runs_typed_command);

// While the find box is focused, typing goes to it and not to the text;
// Escape hands the keys back to the editor.
void test_app_find_box_takes_typing()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  assert(t.Command("editor.action.find"));
  assert(t.Window().search.show && t.Window().search.buf.focused);

  t.Type("zz");  // matches nothing: find would select a match in the text
  assert(t.Window().search.buf.buf == "zz");
  assert(TestApp::Text(*editor) == "hello\n");

  t.Key(SDLK_ESCAPE);
  assert(!t.Window().search.show && !t.Window().search.buf.focused);
  t.Type("x");
  assert(TestApp::Text(*editor) == "xhello\n");
}
REGISTER_TEST(test_app_find_box_takes_typing);

// Dragging the sidebar's edge resizes it by the mouse's movement; dragging it
// to the edge hides the panel on release and restores its width.
void test_app_sidebar_drag_resizes_and_collapses()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  _OpenNotes(t);
  t.Window().app->config.sidebar_side = "left";
  t.Frames(2);
  RedactorWindow &w = t.Window();
  assert(w.layout.show_sidebar && w.layout.show_sidebar_panel);

  F32 y = 300;
  F32 scale = w.scale;
  F32 before = w.layout.sidebar_width;
  F32 edge = w.layout.sidebar_edge_x;
  _Drag(t, edge, y, edge + 60, y);
  assert(std::fabs(w.layout.sidebar_width - (before + 60 / scale)) < 0.5f);
  assert(w.layout.show_sidebar_panel);

  // Dragged past the minimum width, the panel goes on release.
  edge = w.layout.sidebar_edge_x;
  _Drag(t, edge, y, 2, y);
  assert(!w.layout.show_sidebar_panel);
  assert(w.layout.sidebar_width == 400);
}
REGISTER_TEST(test_app_sidebar_drag_resizes_and_collapses);

// Dragging the terminal's top edge resizes the panel; dragging it to the
// bottom of the window hides it.
void test_app_terminal_drag_resizes_and_hides()
{
  if (!std::filesystem::exists("/bin/sh")) TestSkip("no /bin/sh");
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  t.app->config.terminal_cmd = {"/bin/sh"};
  assert(t.Command("workbench.action.toggleTerminal"));
  t.Frames(2);
  RedactorWindow &w = t.Window();
  assert(w.layout.show_term);

  F32 scale = w.scale;
  F32 x = (w.layout.terminal_left_x + w.layout.terminal_right_x) / 2;
  F32 y = w.layout.terminal_edge_y;
  _Drag(t, x, y, x, y - 60);
  // The height is measured from the window's bottom to the pointer, in scaled units.
  auto [out_w, out_h] = w.GetOutputSize();
  assert(std::fabs(w.layout.terminal_height - (out_h - (y - 60)) / scale) < 0.5f);

  _Drag(t, x, w.layout.terminal_edge_y, x, out_h - 2);
  assert(!w.layout.show_term);
  assert(w.layout.terminal_height == 300);
}
REGISTER_TEST(test_app_terminal_drag_resizes_and_hides);

// Ctrl+wheel zooms the text under the pointer, within limits; over the
// sidebar it zooms the sidebar instead.
void test_app_ctrl_wheel_zooms_editor_and_sidebar()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  _OpenNotes(t);
  t.Window().app->config.sidebar_side = "left";
  t.Frames(2);
  RedactorWindow &w = t.Window();
  assert(w.layout.show_sidebar && w.layout.show_sidebar_panel);
  auto [out_w, out_h] = w.GetOutputSize();
  // Well right of the sidebar (see also test_app_ctrl_wheel_beside_left_sidebar_zooms_editor).
  F32 in_editor_x = out_w * 0.95f, mid_y = out_h * 0.5f;

  F32 before = w.font_scale;
  _Wheel(t, in_editor_x, mid_y, 1, SDL_KMOD_CTRL);
  assert(std::fabs(w.font_scale - (before + 0.1f)) < 1e-4f);
  _Wheel(t, in_editor_x, mid_y, -1, SDL_KMOD_CTRL);
  assert(std::fabs(w.font_scale - before) < 1e-4f);

  for (int i = 0; i < 60; i++) _Wheel(t, in_editor_x, mid_y, 1, SDL_KMOD_CTRL);
  assert(w.font_scale == 4.0f);

  F32 editor_zoom = w.font_scale;
  F32 sidebar_before = w.GetSidebarZoom(w.sidebar_view);
  _Wheel(t, w.layout.sidebar_edge_x - 10, mid_y, 1, SDL_KMOD_CTRL);
  assert(w.font_scale == editor_zoom);
  assert(w.GetSidebarZoom(w.sidebar_view) > sidebar_before);
}
REGISTER_TEST(test_app_ctrl_wheel_zooms_editor_and_sidebar);

// With a left sidebar, Ctrl+wheel zooms the sidebar only over the panel: just
// right of its edge the editor zooms. The zone once reached a further sidebar
// width into the editor.
void test_app_ctrl_wheel_beside_left_sidebar_zooms_editor()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  _OpenNotes(t);
  t.Window().app->config.sidebar_side = "left";
  t.Frames(2);
  RedactorWindow &w = t.Window();
  auto [out_w, out_h] = w.GetOutputSize();
  F32 mid_y = out_h * 0.5f;

  F32 editor_before = w.font_scale;
  F32 sidebar_before = w.GetSidebarZoom(w.sidebar_view);
  _Wheel(t, w.layout.sidebar_edge_x + 20, mid_y, 1, SDL_KMOD_CTRL);
  assert(std::fabs(w.font_scale - (editor_before + 0.1f)) < 1e-4f);
  assert(w.GetSidebarZoom(w.sidebar_view) == sidebar_before);

  _Wheel(t, w.layout.sidebar_edge_x - 20, mid_y, 1, SDL_KMOD_CTRL);
  assert(w.GetSidebarZoom(w.sidebar_view) > sidebar_before);
  (void)out_w;
}
REGISTER_TEST(test_app_ctrl_wheel_beside_left_sidebar_zooms_editor);

// A right click in the editor opens its context menu; Escape closes it.
void test_app_right_click_menu_escape_closes()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  t.Frames(2);
  RedactorWindow &w = t.Window();
  Rect r = editor->rect;
  _Press(t, r.x + r.w / 2, r.y + r.h / 2, SDL_BUTTON_RIGHT);
  assert(w.context_menu.open);
  assert(w.context_menu.zone == RedactorWindow::ContextZone::EDITOR);

  t.Key(SDLK_ESCAPE);
  assert(!w.context_menu.open);
  assert(TestApp::Text(*editor) == "hello\n");
}
REGISTER_TEST(test_app_right_click_menu_escape_closes);

// Closing a window with unsaved edits asks first; Escape answers "No" and
// keeps both the window and the edit.
void test_app_unsaved_close_escape_keeps_work()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  t.Type("x");
  t.Send(_WindowEvent(t, SDL_EVENT_WINDOW_CLOSE_REQUESTED));
  t.Frames(2);
  assert(t.Window().unsaved.changes);

  t.Key(SDLK_ESCAPE);
  assert(!t.Window().unsaved.changes && !t.Window().unsaved.closing_window);
  assert(t.app->windows.size() == 1);
  assert(editor->is_dirty);
  assert(TestApp::Text(*editor) == "xhello\n");
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == "hello\n");
}
REGISTER_TEST(test_app_unsaved_close_escape_keeps_work);

// Left moves the unsaved-changes choice to "Yes"; Enter then discards the
// edit and the window closes.
void test_app_unsaved_close_enter_discards()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  _OpenNotes(t);
  t.Type("x");
  t.Send(_WindowEvent(t, SDL_EVENT_WINDOW_CLOSE_REQUESTED));
  t.Frames(2);
  assert(t.Window().popup_nav.selected == 1);

  t.Key(SDLK_LEFT);
  assert(t.Window().popup_nav.selected == 0);
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return t.app->windows.empty(); }));
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == "hello\n");
}
REGISTER_TEST(test_app_unsaved_close_enter_discards);

// Coming back to the window checks open files against the disk: one changed
// elsewhere, and clean, shows its new text.
void test_app_focus_regained_reloads_changed_file()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  std::ofstream(t.workspace / "notes.txt", std::ios::binary) << "changed\n";

  t.Send(_WindowEvent(t, SDL_EVENT_WINDOW_FOCUS_GAINED));
  assert(t.app->disk_check_due);
  assert(t.FramesUntil([&] { return TestApp::Text(*editor) == "changed\n"; }));
  assert(!editor->is_dirty);
}
REGISTER_TEST(test_app_focus_regained_reloads_changed_file);

// A file dragged over the window: the position follows the pointer, and the
// drag ends when it is dropped or cancelled.
void test_app_file_drag_tracks_position()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  _OpenNotes(t);
  RedactorWindow &w = t.Window();

  SDL_Event begin{};
  begin.type = SDL_EVENT_DROP_BEGIN;
  begin.drop.windowID = t.WindowID();
  t.Send(begin);
  assert(w.file_drop_in_progress);

  SDL_Event pos{};
  pos.type = SDL_EVENT_DROP_POSITION;
  pos.drop.windowID = t.WindowID();
  pos.drop.x = 120;
  pos.drop.y = 80;
  t.Send(pos);
  assert(w.file_drop_in_progress);
  assert(w.file_drop_x == 120 && w.file_drop_y == 80);

  SDL_Event done{};
  done.type = SDL_EVENT_DROP_COMPLETE;
  done.drop.windowID = t.WindowID();
  t.Send(done);
  assert(!w.file_drop_in_progress);
}
REGISTER_TEST(test_app_file_drag_tracks_position);

// The debugger's REPL line: Enter sends what was typed to the console (here,
// refused because nothing is paused); typed text never reaches the editor.
void test_app_dap_repl_line_goes_to_console()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  RedactorWindow &w = t.Window();
  assert(t.app->dap.console_output.empty());

  w.dap_repl_input.focused = true;
  t.Type("x + 1");
  assert(w.dap_repl_input.buf == "x + 1");
  t.Key(SDLK_RETURN);
  assert(w.dap_repl_input.buf.empty());
  const auto &out = t.app->dap.console_output;
  assert(out.size() == 2);
  assert(out[0] == "> x + 1");
  assert(out[1] == "[DAP] Cannot evaluate: debugger is not paused.");
  assert(TestApp::Text(*editor) == "hello\n");

  // Escape leaves the REPL and gives the editor its keys back.
  w.dap_repl_input.focused = true;
  t.Key(SDLK_ESCAPE);
  assert(!w.dap_repl_input.focused);
  assert(editor->is_focused);
}
REGISTER_TEST(test_app_dap_repl_line_goes_to_console);

// An AI edit's diff preview: Enter puts the proposed code in place of the
// target range.
void test_app_ai_edit_preview_enter_applies()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  AiEditState &ai = t.Window().ai_edit;
  ai.open = true;
  ai.show_diff_preview = true;
  ai.target_range = {{0, 0}, {0, 5}};
  ai.proposed_code = "HELLO";

  t.Key(SDLK_RETURN);
  assert(!ai.open);
  assert(TestApp::Text(*editor) == "HELLO\n");
  assert(editor->cursor_a.line == 0 && editor->cursor_a.column == 0);
}
REGISTER_TEST(test_app_ai_edit_preview_enter_applies);

// Escape in the same preview discards the proposal.
void test_app_ai_edit_preview_escape_discards()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  AiEditState &ai = t.Window().ai_edit;
  ai.open = true;
  ai.show_diff_preview = true;
  ai.target_range = {{0, 0}, {0, 5}};
  ai.proposed_code = "HELLO";

  t.Key(SDLK_ESCAPE);
  assert(!ai.open);
  assert(TestApp::Text(*editor) == "hello\n");
}
REGISTER_TEST(test_app_ai_edit_preview_escape_discards);

// A shortcut captured in Settings: a bare modifier waits for the key, the
// chord is stored and runs nothing, and the new shortcut then works. Escape
// cancels a capture.
void test_app_keybinding_capture_sets_shortcut()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  _OpenNotes(t);
  RedactorWindow &w = t.Window();
  bool minimap = w.minimap.show;

  w.settings_view.waiting_for_key = true;
  w.settings_view.editing_command_id = "workbench.action.toggleMinimap";
  t.Key(SDLK_LCTRL, SDL_KMOD_LCTRL);
  assert(w.settings_view.waiting_for_key);
  t.Key(SDLK_J, SDL_KMOD_CTRL);
  assert(!w.settings_view.waiting_for_key);
  assert(t.app->config.keybindings["workbench.action.toggleMinimap"] == "Ctrl+J");
  assert(w.minimap.show == minimap);

  t.Key(SDLK_J, SDL_KMOD_CTRL);
  assert(w.minimap.show != minimap);

  w.settings_view.waiting_for_key = true;
  w.settings_view.editing_command_id = "workbench.action.toggleMinimap";
  t.Key(SDLK_ESCAPE);
  assert(!w.settings_view.waiting_for_key);
  assert(t.app->config.keybindings["workbench.action.toggleMinimap"] == "Ctrl+J");
}
REGISTER_TEST(test_app_keybinding_capture_sets_shortcut);

// A press on the minimap scrolls the editor there and leaves the cursor alone.
void test_app_minimap_click_scrolls_without_moving_cursor()
{
  std::string text;
  for (int i = 0; i < 400; i++) text += "line " + std::to_string(i) + "\n";
  TestApp t({{"big.txt", text}}, "big.txt");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.Frames(3);
  RedactorWindow &w = t.Window();
  assert(w.minimap.show && w.minimap.rect.w > 0);

  Editor *editor = t.ActiveEditor();
  BufferCurs cursor = editor->cursor_a;
  F32 scroll_before = editor->target_scroll;
  Rect m = w.minimap.rect;
  t.Click(m.x + m.w / 2, m.y + m.h * 0.8f);
  assert(editor->target_scroll > scroll_before);
  assert(editor->cursor_a.line == cursor.line && editor->cursor_a.column == cursor.column);
}
REGISTER_TEST(test_app_minimap_click_scrolls_without_moving_cursor);

// Search in Files: typing a query and Enter finds it in the project; Down
// selects the first match and Enter opens it with the match selected.
void test_app_search_in_files_opens_result()
{
  TestApp t({{"notes.txt", "world\nhello there\n"}}, "notes.txt");
  _OpenNotes(t);
  assert(t.Command("workbench.action.searchInFiles"));
  RedactorWindow &w = t.Window();
  assert(w.search_view.query_input.focused);

  t.Type("hello");
  assert(w.search_view.query_input.buf == "hello");
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return !w.search_view.results.empty(); }));
  assert(w.search_view.results[0].line == 2);

  t.Key(SDLK_DOWN);
  assert(w.search_view.selected_result == 0);
  t.Key(SDLK_RETURN);
  Editor *editor = t.ActiveEditor();
  assert(editor->cursor_a.line == 1 && editor->cursor_a.column == 0);
  assert(editor->cursor_b.line == 1 && editor->cursor_b.column == 5);
}
REGISTER_TEST(test_app_search_in_files_opens_result);


// The app's inbox is drained once a frame, however many windows are open:
// a task that posts itself again runs once per frame, not once per window.
void test_app_main_inbox_drains_once_per_frame()
{
  TestApp t;
  t.app->CreateWindow("second", 800, 600);
  t.Frames(2);
  assert(t.app->windows.size() == 2);
  int runs = 0;
  std::function<void()> again;
  again = [&] {
    runs++;
    t.app->main_inbox.Post(again);
  };
  t.app->main_inbox.Post(again);
  t.Frames(5);
  assert(runs == 5);
  t.app->main_inbox.Close(); // drops the waiting `again`, which refers to these locals
}
REGISTER_TEST(test_app_main_inbox_drains_once_per_frame);

// A job-pool completion runs on the main thread, once, with two windows open
// (it used to be drained by every window's Frame).
void test_app_job_completion_runs_once_with_two_windows()
{
  TestApp t;
  t.app->CreateWindow("second", 800, 600);
  t.Frames(2);
  assert(t.app->windows.size() == 2);
  struct Job { std::atomic<bool> worked{false}; int completions = 0; std::thread::id ran_on; };
  RefCnt<Job> job = RefCnt<Job>::Make();
  t.app->job_pool.Enqueue([job] { job->worked = true; },
                          [job] {
                            job->completions++;
                            job->ran_on = std::this_thread::get_id();
                          });
  assert(t.FramesUntil([&] { return job->completions > 0; }));
  t.Frames(3);
  assert(job->worked && job->completions == 1);
  assert(job->ran_on == std::this_thread::get_id());
}
REGISTER_TEST(test_app_job_completion_runs_once_with_two_windows);

// A click on a plugin's panel is handled once a frame, not once per window,
// and in the window the user works in. It used to be taken by whichever
// window's Frame came first, so with the second window focused the plugin
// ran against the first one's editor.
void test_app_panel_click_runs_once_in_the_active_window()
{
  TestApp t({{"notes.txt", "hello\n"}, {"other.txt", "other\n"}}, "notes.txt");
  Editor *first = _OpenNotes(t);
  RedactorWindow *second_window = t.app->CreateWindow("second", 800, 600);
  OpenFile(*second_window, (t.workspace / "other.txt").string());
  assert(t.FramesUntil([&] {
    Editor *ed = second_window->GetEditor();
    return ed && std::filesystem::path(ed->file_target.filename).filename() == "other.txt";
  }));
  Editor *second = second_window->GetEditor();

  auto manifest = ExtHost::ParseManifest(
    "[plugin]\nname = \"clicks\"\nmain = \"main.lua\"\n"
    "[[panels]]\nid = \"x\"\ntitle = \"X\"\nrender = \"renderIt\"\n");
  assert(manifest.has_value());
  RefCnt<LuaRunner> runner = RefCnt<LuaRunner>::Make();
  runner->plugin_name = "clicks";
  assert(runner->Init("clicks"));
  assert(runner->RegisterHostModules());
  assert(runner->LoadScript("main.lua", R"(
    local editor = require("redactor.editor")
    function renderIt(panelId) end
    function onPanelEvent(panelId, eventId)
      editor.insertText(0, 0, "clicked ")
    end
  )"));
  t.app->ext_host.RegisterPanels(*manifest, runner);

  t.Send(_WindowEvent(t, SDL_EVENT_WINDOW_FOCUS_GAINED, 1));
  assert(t.app->ActiveWindow() == second_window);
  ScriptHost::QueuePanelEvent("clicks/x", "go");
  t.Frames(3);
  assert(TestApp::Text(*second) == "clicked other\n");
  assert(TestApp::Text(*first) == "hello\n");
}
REGISTER_TEST(test_app_panel_click_runs_once_in_the_active_window);

// Undo/redo through the window, past the easy cases: multi-byte text, across
// lines, around a save, after a reload from disk, and redo after a new edit.
void test_app_undo_multibyte_and_lines()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  t.Type("\xC4\x8D\xC5\xBE\xF0\x9F\x98\x80 ");                     // čž😀
  t.Key(SDLK_RETURN);
  t.Type("\xE2\x82\xAC");                                         // €
  std::string typed = TestApp::Text(*editor);
  assert(typed == "\xC4\x8D\xC5\xBE\xF0\x9F\x98\x80 \n\xE2\x82\xAChello\n");
  while (TestApp::Text(*editor) != "hello\n") {
    std::string before = TestApp::Text(*editor);
    assert(t.Command("editor.action.undo"));
    assert(TestApp::Text(*editor) != before);                     // every undo does something
  }
  while (TestApp::Text(*editor) != typed) {
    std::string before = TestApp::Text(*editor);
    assert(t.Command("editor.action.redo"));
    assert(TestApp::Text(*editor) != before);
  }
}
REGISTER_TEST(test_app_undo_multibyte_and_lines);

void test_app_undo_around_save()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  t.Type("abc");
  assert(t.Command("workbench.action.saveFile"));
  t.Frames(2);
  assert(!editor->is_dirty);
  assert(t.Command("editor.action.undo"));
  assert(TestApp::Text(*editor) == "hello\n");
  assert(editor->is_dirty);                                       // differs from the file now
  assert(t.Command("editor.action.redo"));
  assert(TestApp::Text(*editor) == "abchello\n");
}
REGISTER_TEST(test_app_undo_around_save);

void test_app_redo_dropped_by_new_edit()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  t.Type("abc");
  assert(t.Command("editor.action.undo"));
  t.Type("x");
  assert(t.Command("editor.action.redo"));                        // nothing to redo
  assert(TestApp::Text(*editor) == "xhello\n");
}
REGISTER_TEST(test_app_redo_dropped_by_new_edit);

// A clean file changed on disk reloads; undo afterwards must not apply the
// old positions to the new text.
void test_app_undo_after_reload_from_disk()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *editor = _OpenNotes(t);
  t.Type("abcdef ");
  assert(t.Command("workbench.action.saveFile"));
  t.Frames(2);
  std::ofstream(t.workspace / "notes.txt", std::ios::binary) << "x\n";
  t.Send(_WindowEvent(t, SDL_EVENT_WINDOW_FOCUS_GAINED));
  assert(t.FramesUntil([&] { return TestApp::Text(*editor) == "x\n"; }));
  // The reload is one undo step: back to the saved text, then on through
  // the typing, never a mix of old positions and new text.
  assert(t.Command("editor.action.undo"));
  assert(TestApp::Text(*editor) == "abcdef hello\n");
  for (int i = 0; i < 5; i++) t.Command("editor.action.undo");
  assert(TestApp::Text(*editor) == "hello\n");
}
REGISTER_TEST(test_app_undo_after_reload_from_disk);
