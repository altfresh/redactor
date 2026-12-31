#include "test_app.hpp"

// The window, file and session commands, run by id as the palette runs them.

static bool _RunOn(TestApp &t, RedactorWindow &window, const char *id)
{
  CommandContext ctx(window);
  bool ran = t.app->commands.Execute(id, ctx);
  t.Frames(1);
  return ran;
}

// The active leaf's open tabs in `window`.
static size_t _Tabs(RedactorWindow &window)
{
  DockNode *leaf = window.dock.GetActiveLeaf();
  return leaf ? leaf->tabs.size() : 0;
}

// New Window adds a window; Close Window closes the one it ran in, but never
// the last.
void test_app_window_commands_new_and_close()
{
  TestApp t;
  assert(t.app->windows.size() == 1);
  assert(t.Command("workbench.action.closeWindow"));
  assert(!t.Window().pending_close);  // the last window stays

  assert(t.Command("workbench.action.newWindow"));
  assert(t.app->windows.size() == 2);
  RedactorWindow &second = t.Window(1);
  assert(_RunOn(t, second, "workbench.action.closeWindow"));
  assert(t.FramesUntil([&] { return t.app->windows.size() == 1; }));
}
REGISTER_TEST(test_app_window_commands_new_and_close);

// Move Tab to Next Window takes the active tab out of this window and into
// the next; with one window, or no tab, it does nothing.
void test_app_window_commands_move_tab_to_next_window()
{
  TestApp t({{"a.txt", "a\n"}}, "a.txt");
  RedactorWindow &first = t.Window();
  assert(t.FramesUntil([&] { return first.GetEditor() != nullptr; }));
  assert(!_RunOn(t, first, "workbench.action.moveTabToNextWindow"));  // only one window
  assert(first.GetEditor());

  t.app->CreateWindow("second", 800, 600);
  t.Frames(2);
  RedactorWindow &second = t.Window(1);
  size_t before = _Tabs(second);
  // No frame runs before the checks: it would close, and free, the first window.
  CommandContext ctx(first);
  assert(t.app->commands.Execute("workbench.action.moveTabToNextWindow", ctx));
  assert(_Tabs(second) == before + 1);
  assert(second.GetEditor());
  assert(!first.GetEditor());

  // That was the first window's only tab: it closes.
  assert(first.pending_close);
  RedactorWindow *kept = &second;
  t.Frames(2);
  assert(t.app->windows.size() == 1 && t.app->windows[0].get() == kept);
}
REGISTER_TEST(test_app_window_commands_move_tab_to_next_window);

// Move Tab to New Window opens a window holding the tab; with no tab it fails.
void test_app_window_commands_move_tab_to_new_window()
{
  TestApp t({{"a.txt", "a\n"}}, "a.txt");
  RedactorWindow &first = t.Window();
  assert(t.FramesUntil([&] { return first.GetEditor() != nullptr; }));
  assert(_RunOn(t, first, "workbench.action.moveTabToNewWindow"));
  assert(t.app->windows.size() == 2);
  assert(!first.GetEditor());
  assert(t.Window(1).GetEditor());
  assert(!_RunOn(t, first, "workbench.action.moveTabToNewWindow"));  // nothing left to move
}
REGISTER_TEST(test_app_window_commands_move_tab_to_new_window);

// Two tabs open in the first window, which is placed at (100, 100); returns
// the active leaf holding them.
static DockNode *_TwoTabs(TestApp &t)
{
  RedactorWindow &first = t.Window();
  assert(t.FramesUntil([&] { return first.GetEditor() != nullptr; }));
  OpenFile(first, (t.workspace / "b.txt").string());
  t.Frames(2);
  SDL_SetWindowPosition(first.sdl_window, 100, 100);
  t.Frames(1);
  DockNode *leaf = first.dock.GetActiveLeaf();
  assert(leaf && leaf->tabs.size() == 2);
  return leaf;
}

// The middle of `window`, in screen coordinates.
static void _Middle(RedactorWindow &window, float *x, float *y)
{
  int wx = 0, wy = 0, ww = 0, wh = 0;
  SDL_GetWindowPosition(window.sdl_window, &wx, &wy);
  SDL_GetWindowSize(window.sdl_window, &ww, &wh);
  *x = wx + ww / 2.0f;
  *y = wy + wh / 2.0f;
}

// A tab dragged out of its window and let go on the desktop opens a window of
// its own, placed by the cursor.
void test_app_tab_drop_outside_opens_new_window()
{
  TestApp t({{"a.txt", "a\n"}, {"b.txt", "b\n"}}, "a.txt");
  DockNode *leaf = _TwoTabs(t);
  RedactorWindow &first = t.Window();
  int moved = leaf->tabs[0];

  float x = -50000, y = -50000;  // nowhere near any window
  assert(ResolveTabDropOutside(first, leaf->id, 0, x, y).kind == TabDropOutside::Kind::NEW_WINDOW);
  assert(DropTabOutsideWindow(first, leaf->id, 0, x, y));
  t.Frames(2);
  assert(t.app->windows.size() == 2);
  assert(leaf->tabs.size() == 1 && leaf->tabs[0] != moved);
  RedactorWindow &opened = t.Window(1);
  assert(opened.dock.GetActiveLeaf()->editor_index == moved);
  assert(opened.GetEditor() == t.app->editor_controller.editors[moved].get());
}
REGISTER_TEST(test_app_tab_drop_outside_opens_new_window);

// Let go over another Redactor window, the tab moves into it.
void test_app_tab_drop_on_other_window_moves_tab()
{
  TestApp t({{"a.txt", "a\n"}, {"b.txt", "b\n"}}, "a.txt");
  DockNode *leaf = _TwoTabs(t);
  RedactorWindow &first = t.Window();
  int first_w = 0, first_h = 0;
  SDL_GetWindowSize(first.sdl_window, &first_w, &first_h);
  RedactorWindow *second = t.app->CreateWindow("second", 400, 300);
  SDL_SetWindowPosition(second->sdl_window, 100 + first_w + 200, 100);
  t.Frames(2);
  int moved = leaf->tabs[1];
  size_t before = second->dock.GetActiveLeaf()->tabs.size();

  float x, y;
  _Middle(*second, &x, &y);
  TabDropOutside drop = ResolveTabDropOutside(first, leaf->id, 1, x, y);
  assert(drop.kind == TabDropOutside::Kind::OTHER_WINDOW && drop.window == second);
  assert(DropTabOutsideWindow(first, leaf->id, 1, x, y));
  t.Frames(2);
  assert(t.app->windows.size() == 2);
  assert(leaf->tabs.size() == 1 && leaf->tabs[0] != moved);
  assert(second->dock.GetActiveLeaf()->tabs.size() == before + 1);
  assert(second->dock.GetActiveLeaf()->editor_index == moved);

  // A window's only tab can go to another window too; the window it leaves
  // empty closes.
  assert(DropTabOutsideWindow(first, leaf->id, 0, x, y));
  assert(first.pending_close);
  t.Frames(2);
  assert(t.app->windows.size() == 1 && t.app->windows[0].get() == second);
  assert(second->dock.GetActiveLeaf()->tabs.size() == before + 2);
}
REGISTER_TEST(test_app_tab_drop_on_other_window_moves_tab);

// A moved image tab takes its texture along: it draws in the window it went
// to, and is freed there, with the window it came from long closed.
void test_app_moved_image_tab_outlives_its_window()
{
  TestApp t;
  std::filesystem::path logo = t.workspace / "logo.png";
  std::filesystem::copy_file(Paths::Resource("assets/logo.png"), logo);
  RedactorWindow &first = t.Window();
  OpenFile(first, logo.string());
  assert(t.FramesUntil([&] { return first.GetEditor() && first.GetEditor()->IsImage(); }));
  Editor *editor = first.GetEditor();
  assert(editor->Image()->loaded);

  RedactorWindow *second = t.app->CreateWindow("second", 400, 300);
  DockNode *leaf = first.dock.GetActiveLeaf();
  assert(MoveTabToWindow(first, leaf->id, leaf->active_tab_index, *second));
  assert(editor->res == &second->res.pack);
  assert(editor->Image()->loaded && second->res.pack.GetImage(editor->Image()->image_res_id));
  assert(!first.res.pack.GetImage(editor->Image()->image_res_id));
  first.pending_close = true;
  t.Frames(2);
  assert(t.app->windows.size() == 1 && second->GetEditor() == editor);
}
REGISTER_TEST(test_app_moved_image_tab_outlives_its_window);

// A file shown in two windows stays usable when the one it was opened in closes.
void test_app_editor_in_two_windows_outlives_the_first()
{
  TestApp t({{"a.txt", "a\n"}}, "a.txt");
  RedactorWindow &first = t.Window();
  assert(t.FramesUntil([&] { return first.GetEditor() != nullptr; }));
  Editor *editor = first.GetEditor();
  int index = first.dock.GetActiveLeaf()->editor_index;

  RedactorWindow *second = t.app->CreateWindow("second", 400, 300);
  EnsureEditorInTabs(*second, index);
  t.Frames(1);
  assert(editor->res == &first.res.pack);
  first.pending_close = true;
  t.Frames(2);
  assert(t.app->windows.size() == 1 && second->GetEditor() == editor);
  assert(editor->res == &second->res.pack);
}
REGISTER_TEST(test_app_editor_in_two_windows_outlives_the_first);

// ...but not when someone typed into a terminal of that window: its shell
// would go with it.
void test_app_tab_drop_last_tab_keeps_window_with_used_terminal()
{
  TestApp t({{"a.txt", "a\n"}}, "a.txt");
  RedactorWindow &first = t.Window();
  assert(t.FramesUntil([&] { return first.GetEditor() != nullptr; }));
  SDL_SetWindowPosition(first.sdl_window, 100, 100);
  int first_w = 0, first_h = 0;
  SDL_GetWindowSize(first.sdl_window, &first_w, &first_h);
  RedactorWindow *second = t.app->CreateWindow("second", 400, 300);
  SDL_SetWindowPosition(second->sdl_window, 100 + first_w + 200, 100);
  t.Frames(2);
  if (first.terminals.empty()) first.CreateTerminal();
  first.terminals[0]->has_input = true;
  DockNode *leaf = first.dock.GetActiveLeaf();
  assert(leaf && leaf->tabs.size() == 1);

  float x, y;
  _Middle(*second, &x, &y);
  assert(DropTabOutsideWindow(first, leaf->id, 0, x, y));
  t.Frames(2);
  assert(!first.pending_close && t.app->windows.size() == 2);
  assert(!first.GetEditor());
}
REGISTER_TEST(test_app_tab_drop_last_tab_keeps_window_with_used_terminal);

// Let go over its own window, or the window's only tab let go on the desktop:
// nothing moves.
void test_app_tab_drop_outside_cancels()
{
  TestApp t({{"a.txt", "a\n"}, {"b.txt", "b\n"}}, "a.txt");
  DockNode *leaf = _TwoTabs(t);
  RedactorWindow &first = t.Window();
  float x, y;
  _Middle(first, &x, &y);
  assert(ResolveTabDropOutside(first, leaf->id, 0, x, y).kind == TabDropOutside::Kind::CANCEL);
  assert(!DropTabOutsideWindow(first, leaf->id, 0, x, y));
  assert(!DropTabOutsideWindow(first, leaf->id, 7, -50000, -50000));  // no such tab
  assert(t.app->windows.size() == 1 && leaf->tabs.size() == 2);

  CloseTab(first, leaf->id, 1);
  t.Frames(2);
  assert(leaf->tabs.size() == 1);
  assert(ResolveTabDropOutside(first, leaf->id, 0, -50000, -50000).kind == TabDropOutside::Kind::CANCEL);
  assert(!DropTabOutsideWindow(first, leaf->id, 0, -50000, -50000));
  assert(t.app->windows.size() == 1 && first.GetEditor());
}
REGISTER_TEST(test_app_tab_drop_outside_cancels);

// Exit asks the window to close; a clean one closes at once.
void test_app_window_commands_exit()
{
  TestApp t;
  assert(!t.Window().pending_close);
  CommandContext ctx(t.Window());
  assert(t.app->commands.Execute("workbench.action.exit", ctx));
  assert(t.Window().pending_close);
  assert(t.FramesUntil([&] { return t.app->windows.empty(); }));
}
REGISTER_TEST(test_app_window_commands_exit);

// New File opens an empty tab; Home, Settings and Keyboard Shortcuts open
// their special tabs and reuse them the second time.
void test_app_workbench_commands_new_file_and_special_tabs()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  size_t editors = t.app->editor_controller.editors.size();
  assert(t.Command("workbench.action.newFile"));
  assert(t.app->editor_controller.editors.size() == editors + 1);
  assert(w.GetEditor() && TestApp::Text(*w.GetEditor()).empty());

  struct Case { const char *id; bool Editor::*flag; };
  for (const Case &c : {Case{"workbench.action.openHome", &Editor::is_home},
                        Case{"workbench.action.openSettings", &Editor::is_settings},
                        Case{"workbench.action.openKeybindings", &Editor::is_keybindings}}) {
    assert(t.Command(c.id));
    Editor *ed = w.GetEditor();
    assert(ed && ed->*c.flag);
    size_t count = t.app->editor_controller.editors.size();
    assert(t.Command(c.id));
    assert(t.app->editor_controller.editors.size() == count);
    assert(w.GetEditor() && w.GetEditor()->*c.flag);
  }
}
REGISTER_TEST(test_app_workbench_commands_new_file_and_special_tabs);

// The built-in pickers open in the mode their command names.
void test_app_workbench_commands_pickers()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  assert(t.Command("workbench.action.openFilePicker"));
  assert(w.file_picker.mode == FilePickerMode::OPEN_FILE);
  w.file_picker.mode = FilePickerMode::NONE;
  assert(t.Command("workbench.action.openFolderPicker"));
  assert(w.file_picker.mode == FilePickerMode::OPEN_FOLDER);
}
REGISTER_TEST(test_app_workbench_commands_pickers);

// A saved session comes back: the open file is restored after being closed.
void test_app_workbench_commands_session_round_trip()
{
  TestApp t({{"keep.txt", "keep\n"}}, "keep.txt");
  RedactorWindow &w = t.Window();
  assert(t.FramesUntil([&] { return w.GetEditor() != nullptr; }));
  assert(t.Command("workbench.action.saveSession"));
  assert(t.Command("workbench.action.closeTab"));
  assert(!w.GetEditor());
  assert(t.Command("workbench.action.restoreLatestSession"));
  t.Frames(2);
  assert(w.GetEditor());
  assert(w.GetEditor()->file_target.filename == (t.workspace / "keep.txt").string());
}
REGISTER_TEST(test_app_workbench_commands_session_round_trip);

// A long path in the file picker scrolls so the cursor stays in view: the
// scroll follows the measured text, not a fixed width per character.
void test_app_file_picker_long_input_keeps_cursor_visible()
{
  TestApp t;
  RedactorWindow &w = t.Window();
  assert(t.Command("workbench.action.openFilePicker"));
  TextInput &in = w.file_picker.path_input;
  in.buf.clear();
  in.cursor = 0;
  in.focused = true;
  for (int i = 0; i < 15; i++) t.Type("abcdefghij");
  t.Frames(3);
  assert(in.buf.size() == 150 && in.cursor == 150);
  // Back left from the end: the box must scroll back with the cursor.
  for (int i = 0; i < 105; i++) t.Key(SDLK_LEFT);
  t.Frames(3);
  assert(in.cursor == 45);

  // In layout units, as the input measured it while building the frame.
  w.res.pack.SetFontPhase(FontPhase::LAYOUT);
  F32 cursor_x = GetTextSize(w.res.pack, "font.ui", in.buf.substr(0, in.cursor)).x;
  const FocusElement *box = nullptr;
  for (auto &[hash, el] : w.focus.elements) {
    // The input scrolls as far as its text overflows; of the elements that
    // do (it and its parent row), it is the narrower.
    if (el.scroll_max.x <= 0 || el.rect.w <= 0) continue;
    if (!box || el.scroll_max.x > box->scroll_max.x || (el.scroll_max.x == box->scroll_max.x && el.rect.w < box->rect.w)) box = &el;
  }
  assert(box && "the input can scroll");
  F32 shown_x = cursor_x + box->scroll.x;  // where the cursor is in the box
  assert(shown_x >= 0 && shown_x <= box->rect.w);
}
REGISTER_TEST(test_app_file_picker_long_input_keeps_cursor_visible);
