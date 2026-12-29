// The window's own event handling (RedactorWindow::Event) on a real window
// (test_app.hpp): dragging its edges and dividers, the wheel, the inputs
// that take the keyboard, and window events.
#include "test_app.hpp"
#include "Basics/Fnv64.hpp"
#include "Basics/Paths.hpp"
#include <cmath>

namespace {

namespace fs = std::filesystem;

void _Move(TestApp &t, float x, float y, bool held)
{
  SDL_Event e{};
  e.type = SDL_EVENT_MOUSE_MOTION;
  e.motion.windowID = t.WindowID();
  e.motion.x = x;
  e.motion.y = y;
  e.motion.state = held ? SDL_BUTTON_LMASK : 0;
  t.Send(e);
}

void _Button(TestApp &t, float x, float y, bool down)
{
  SDL_Event e{};
  e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
  e.button.windowID = t.WindowID();
  e.button.button = SDL_BUTTON_LEFT;
  e.button.down = down;
  e.button.clicks = 1;
  e.button.x = x;
  e.button.y = y;
  t.Send(e);
}

// Presses at (x0, y0), moves to (x1, y1) in steps with frames between, releases.
void _Drag(TestApp &t, float x0, float y0, float x1, float y1, int steps = 6)
{
  _Move(t, x0, y0, false);
  t.Frames(1);
  _Button(t, x0, y0, true);
  t.Frames(1);
  for (int i = 1; i <= steps; i++) {
    _Move(t, x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps, true);
    t.Frames(1);
  }
  _Button(t, x1, y1, false);
  t.Frames(2);
}

// The wheel at (x, y), with Ctrl held (SDL's own modifier state, as the
// window reads it) when `ctrl`.
void _Wheel(TestApp &t, float x, float y, float dy, bool ctrl = false, float dx = 0)
{
  if (ctrl) SDL_SetModState(SDL_KMOD_CTRL);
  SDL_Event e{};
  e.type = SDL_EVENT_MOUSE_WHEEL;
  e.wheel.windowID = t.WindowID();
  e.wheel.x = dx;
  e.wheel.y = dy;
  e.wheel.mouse_x = x;
  e.wheel.mouse_y = y;
  t.Send(e);
  SDL_SetModState(SDL_KMOD_NONE);
  t.Frames(2);
}

Editor *_Open(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.Frames(2);
  return t.ActiveEditor();
}

} // namespace

// Find in files: results come in, the arrows go through them, Enter opens one
// with the match selected.
void test_events_search_in_files()
{
  TestApp t({{"a.txt", "first line\nhas the needle here\n"}, {"b.txt", "no match\nnor here\nneedle again\n"}}, "a.txt");
  _Open(t);
  RedactorWindow &w = t.Window();
  assert(t.Command("workbench.action.searchInFiles"));
  t.Frames(2);
  w.search_view.query_input.focused = true;
  w.search_view.path_input.buf = t.workspace.string();
  t.Type("needle");
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return w.search_view.results.size() >= 2; }, 1000));
  assert(w.search_view.selected_result == -1);  // none yet
  t.Key(SDLK_DOWN);
  assert(w.search_view.selected_result == 0);
  t.Key(SDLK_UP);  // wraps to the last
  int last = (int)w.search_view.results.size() - 1;
  assert(w.search_view.selected_result == last);
  auto chosen = w.search_view.results[last];
  t.Key(SDLK_RETURN);
  t.Frames(2);
  Editor *editor = t.ActiveEditor();
  assert(fs::path(editor->file_target.filename) == fs::path(chosen.file));
  assert(editor->cursor_a.line == chosen.line - 1);
  // Tab moves between the query and the folder; Escape leaves them.
  w.search_view.query_input.focused = true;
  t.Key(SDLK_TAB);
  assert(w.search_view.path_input.focused);
  t.Key(SDLK_TAB);
  assert(w.search_view.query_input.focused);
  t.Key(SDLK_ESCAPE);
  assert(!w.search_view.query_input.focused);
}
REGISTER_TEST(test_events_search_in_files);

// The sidebar and terminal edges resize them when dragged; a sidebar on the right too.
void test_events_drag_edges()
{
  TestApp t({{"notes.txt", "x\n"}}, "notes.txt");
  _Open(t);
  RedactorWindow &w = t.Window();
  w.layout.show_sidebar = w.layout.show_sidebar_panel = true;
  w.layout.show_term = true;
  t.Frames(3);
  float y = w.layout.status_bar_top_y / 2;
  F32 width = w.layout.sidebar_width;
  _Drag(t, w.layout.sidebar_edge_x, y, w.layout.sidebar_edge_x + 80, y);
  assert(w.layout.sidebar_width > width + 20);

  F32 height = w.layout.terminal_height;
  float x = (w.layout.terminal_left_x + w.layout.terminal_right_x) / 2;
  _Drag(t, x, w.layout.terminal_edge_y, x, w.layout.terminal_edge_y - 80);
  assert(w.layout.terminal_height > height + 20);

  t.app->config.sidebar_side = "right";
  t.Frames(3);
  width = w.layout.sidebar_width;
  _Drag(t, w.layout.sidebar_edge_x, y, w.layout.sidebar_edge_x - 80, y);
  assert(w.layout.sidebar_width > width + 20);
}
REGISTER_TEST(test_events_drag_edges);

// The divider between two splits moves when dragged.
void test_events_drag_split_divider()
{
  TestApp t({{"notes.txt", "x\n"}}, "notes.txt");
  _Open(t);
  assert(t.Command("workbench.action.splitEditorRight"));
  t.Frames(3);
  RedactorWindow &w = t.Window();
  DockNode *root = w.dock.root.get();
  assert(root && !root->IsLeaf());
  float divider_x = root->first->computed_rect.x + root->first->computed_rect.w;
  float y = root->computed_rect.y + root->computed_rect.h / 2;
  float ratio = root->ratio;
  _Drag(t, divider_x, y, divider_x - 120, y);
  assert(root->ratio < ratio - 0.05f);
}
REGISTER_TEST(test_events_drag_split_divider);

// A tab dragged into the other pane moves there; Escape mid-drag cancels.
void test_events_drag_tab_to_other_pane()
{
  TestApp t({{"a.txt", "a\n"}, {"b.txt", "b\n"}}, "a.txt");
  _Open(t);
  RedactorWindow &w = t.Window();
  OpenFile(w, (t.workspace / "b.txt").string());
  t.Frames(3);
  assert(t.Command("workbench.action.splitEditorRight"));
  t.Frames(3);
  DockNode *root = w.dock.root.get();
  DockNode *left = root->first.get(), *right = root->second.get();
  size_t left_tabs = left->tabs.size();
  assert(left_tabs == 2 && right->tabs.empty());

  // The first tab sits at the start of the left pane's tab bar.
  float tab_x = left->computed_rect.x + 30, tab_y = left->computed_rect.y + 10;
  float drop_x = right->computed_rect.x + right->computed_rect.w / 2;
  float drop_y = right->computed_rect.y + right->computed_rect.h / 2;
  _Move(t, tab_x, tab_y, false);
  t.Frames(1);
  _Button(t, tab_x, tab_y, true);
  t.Frames(1);
  _Move(t, tab_x + 40, tab_y + 20, true);
  t.Frames(1);
  t.Key(SDLK_ESCAPE);  // cancelled: nothing moves
  _Button(t, tab_x + 40, tab_y + 20, false);
  t.Frames(2);
  assert(!w.tab_drag.dragging && left->tabs.size() == left_tabs);

  _Move(t, tab_x, tab_y, false);
  t.Frames(1);
  _Button(t, tab_x, tab_y, true);
  t.Frames(1);
  for (int i = 1; i <= 10; i++) {
    _Move(t, tab_x + (drop_x - tab_x) * i / 10, tab_y + (drop_y - tab_y) * i / 10, true);
    t.Frames(1);
  }
  assert(w.tab_drag.dragging);
  _Button(t, drop_x, drop_y, false);
  t.Frames(3);
  assert(!w.tab_drag.dragging);
  assert(w.dock.FindLeafAt(drop_x, drop_y)->tabs.size() == 1);
  assert(left->tabs.size() == left_tabs - 1);
}
REGISTER_TEST(test_events_drag_tab_to_other_pane);

// Without desktop-wide mouse coordinates (the dummy driver here, like
// Wayland), a tab let go outside the window stays where it was.
void test_events_drag_tab_out_of_window_without_global_mouse()
{
  TestApp t({{"a.txt", "a\n"}, {"b.txt", "b\n"}}, "a.txt");
  _Open(t);
  RedactorWindow &w = t.Window();
  OpenFile(w, (t.workspace / "b.txt").string());
  t.Frames(3);
  assert(!GlobalMouseIsReliable());
  DockNode *leaf = w.dock.GetActiveLeaf();
  std::vector<int> tabs = leaf->tabs;
  assert(tabs.size() == 2);

  float tab_x = leaf->computed_rect.x + 30, tab_y = leaf->computed_rect.y + 10;
  _Move(t, tab_x, tab_y, false);
  t.Frames(1);
  _Button(t, tab_x, tab_y, true);
  t.Frames(1);
  for (int i = 1; i <= 6; i++) {
    _Move(t, tab_x - 60 * i, tab_y - 20 * i, true);
    t.Frames(1);
  }
  assert(w.tab_drag.dragging);
  _Button(t, tab_x - 360, tab_y - 120, false);
  t.Frames(2);
  assert(!w.tab_drag.dragging);
  assert(t.app->windows.size() == 1);
  assert(w.dock.GetActiveLeaf()->tabs == tabs);
}
REGISTER_TEST(test_events_drag_tab_out_of_window_without_global_mouse);

// A click on the minimap scrolls the text there; a drag keeps scrolling.
void test_events_minimap_click_and_drag()
{
  std::string text;
  for (int i = 0; i < 400; i++) text += "line " + std::to_string(i) + " of the file\n";
  TestApp t({{"notes.txt", text}}, "notes.txt");
  Editor *editor = _Open(t);
  RedactorWindow &w = t.Window();
  w.minimap.show = true;
  t.Frames(3);
  assert(w.minimap.rect.w > 0 && w.minimap.rect.h > 0);
  F32 before = editor->target_scroll;
  float x = w.minimap.rect.x + w.minimap.rect.w / 2;
  _Drag(t, x, w.minimap.rect.y + w.minimap.rect.h * 0.6f, x, w.minimap.rect.y + w.minimap.rect.h * 0.8f);
  assert(editor->target_scroll > before);
  assert(!w.minimap.dragging);
}
REGISTER_TEST(test_events_minimap_click_and_drag);

// A file dragged over the window (begin, position) then dropped opens; the
// drag state is cleared either way.
void test_events_file_drop_sequence()
{
  TestApp t({{"a.txt", "a\n"}, {"dropped.txt", "dropped\n"}}, "a.txt");
  Editor *editor = _Open(t);
  RedactorWindow &w = t.Window();
  std::string path = (t.workspace / "dropped.txt").string();
  float x = editor->rect.x + editor->rect.w / 2, y = editor->rect.y + editor->rect.h / 2;
  for (SDL_EventType type : {SDL_EVENT_DROP_BEGIN, SDL_EVENT_DROP_POSITION, SDL_EVENT_DROP_FILE, SDL_EVENT_DROP_COMPLETE}) {
    SDL_Event e{};
    e.type = type;
    e.drop.windowID = t.WindowID();
    e.drop.x = x;
    e.drop.y = y;
    if (type == SDL_EVENT_DROP_FILE) e.drop.data = path.c_str();
    t.Send(e);
    if (type == SDL_EVENT_DROP_POSITION) assert(w.file_drop_in_progress);
    t.Frames(1);
  }
  assert(!w.file_drop_in_progress);
  assert(t.FramesUntil([&] { return t.ActiveEditor() && TestApp::Text(*t.ActiveEditor()) == "dropped\n"; }));
}
REGISTER_TEST(test_events_file_drop_sequence);

// Ctrl+wheel zooms what's under the pointer: the text, the sidebar, the terminal.
void test_events_ctrl_wheel_zoom()
{
  TestApp t({{"notes.txt", "x\n"}}, "notes.txt");
  Editor *editor = _Open(t);
  RedactorWindow &w = t.Window();
  w.layout.show_sidebar = w.layout.show_sidebar_panel = true;
  w.layout.show_term = true;
  t.Frames(3);

  // Over the text, also near the sidebar's edge.
  F32 font = w.font_scale;
  _Wheel(t, editor->rect.x + 40, editor->rect.y + 20, 1, true);
  assert(w.font_scale > font);

  F32 sidebar_zoom = w.GetSidebarZoom(w.sidebar_view);
  _Wheel(t, w.layout.sidebar_edge_x - 40, w.layout.status_bar_top_y / 2, 1, true);
  assert(w.GetSidebarZoom(w.sidebar_view) > sidebar_zoom);

  F32 term = w.terminal_font_scale;
  _Wheel(t, (w.layout.terminal_left_x + w.layout.terminal_right_x) / 2, w.layout.terminal_edge_y + 20, -1, true);
  assert(w.terminal_font_scale < term);

  // Without Ctrl: a scroll, sideways too.
  _Wheel(t, editor->rect.x + 100, editor->rect.y + 50, -3, false, 2);
  assert(t.Frames(2) == SDL_APP_CONTINUE);
}
REGISTER_TEST(test_events_ctrl_wheel_zoom);

// Recording a shortcut in the Keyboard Shortcuts view: a bare modifier is
// waited past, the chord is bound (and works), Escape cancels.
void test_events_record_shortcut()
{
  TestApp t({{"notes.txt", "x\n"}}, "notes.txt");
  _Open(t);
  RedactorWindow &w = t.Window();
  w.keybindings_view.waiting_for_key = true;
  w.keybindings_view.editing_command_id = "workbench.action.toggleMinimap";
  t.Key(SDLK_LCTRL, SDL_KMOD_CTRL);
  assert(w.keybindings_view.waiting_for_key);
  t.Key(SDLK_K, (SDL_Keymod)(SDL_KMOD_CTRL | SDL_KMOD_ALT));
  assert(!w.keybindings_view.waiting_for_key);
  assert(t.app->config.keybindings["workbench.action.toggleMinimap"] == "Ctrl+Alt+K");
  bool minimap = w.minimap.show;
  t.Key(SDLK_K, (SDL_Keymod)(SDL_KMOD_CTRL | SDL_KMOD_ALT));
  assert(w.minimap.show != minimap);

  w.settings_view.waiting_for_key = true;
  w.settings_view.editing_command_id = "workbench.action.toggleSidebar";
  t.Key(SDLK_ESCAPE);
  assert(!w.settings_view.waiting_for_key);
  assert(t.app->config.keybindings.count("workbench.action.toggleSidebar") == 0);
}
REGISTER_TEST(test_events_record_shortcut);

// The debugger's REPL and target boxes take typing; the REPL says when it can't evaluate.
void test_events_debugger_inputs()
{
  TestApp t({{"notes.txt", "x\n"}}, "notes.txt");
  _Open(t);
  RedactorWindow &w = t.Window();
  assert(t.Command("workbench.action.debug.openSidebar"));
  w.dap_target_input.focused = true;
  t.Type("/tmp/prog");
  assert(t.app->dap.cpp_debug_target == "/tmp/prog");
  t.Key(SDLK_RETURN);
  assert(!w.dap_target_input.focused);

  w.dap_repl_input.focused = true;
  t.Type("1+1");
  t.Key(SDLK_RETURN);
  auto &out = t.app->dap.console_output;
  assert(out.size() >= 2 && out[out.size() - 2] == "> 1+1");
  assert(out.back().find("not paused") != std::string::npos);
  t.Key(SDLK_ESCAPE);
  assert(!w.dap_repl_input.focused);
}
REGISTER_TEST(test_events_debugger_inputs);

// Window events: resized, focus, minimized and restored keep the window working.
void test_events_window_events()
{
  TestApp t({{"notes.txt", "x\n"}}, "notes.txt");
  _Open(t);
  for (SDL_EventType type : {SDL_EVENT_WINDOW_RESIZED, SDL_EVENT_WINDOW_FOCUS_LOST, SDL_EVENT_WINDOW_FOCUS_GAINED,
                             SDL_EVENT_WINDOW_MINIMIZED, SDL_EVENT_WINDOW_RESTORED}) {
    SDL_Event e{};
    e.type = type;
    e.window.windowID = t.WindowID();
    e.window.data1 = 1000;
    e.window.data2 = 700;
    t.Send(e);
    assert(t.Frames(2) == SDL_APP_CONTINUE);
  }
}
REGISTER_TEST(test_events_window_events);

// Vim's :vsp, :sp, :e and :q act on the window (EditorEvent). A split opens
// an empty pane, as Split Editor Right/Down do; :vsp puts it beside, :sp below.
void test_events_vim_window_commands()
{
  TestApp t({{"notes.txt", "x\n"}, {"other.txt", "other\n"}}, "notes.txt");
  _Open(t);
  RedactorWindow &w = t.Window();
  assert(t.Command("workbench.action.toggleVimMode"));
  uint64_t notes_leaf = w.dock.active_leaf_id;
  auto run = [&](const std::string &command) {
    w.dock.active_leaf_id = notes_leaf;
    t.Frames(1);
    t.ActiveEditor()->is_focused = true;
    t.Type(":");
    t.Type(command);
    t.Key(SDLK_RETURN);
    t.Frames(2);
  };

  run("vsp");
  DockNode *split = w.dock.FindNode(notes_leaf);
  assert(split && !split->IsLeaf() && split->split == DockSplitDirection::HORIZONTAL);  // side by side
  notes_leaf = split->first->id;
  run("sp");
  split = w.dock.FindNode(notes_leaf);
  assert(split && !split->IsLeaf() && split->split == DockSplitDirection::VERTICAL);  // one above the other
  notes_leaf = split->first->id;

  w.dock.active_leaf_id = notes_leaf;
  t.Frames(1);
  t.ActiveEditor()->is_focused = true;
  t.Type(":");
  t.Type("e " + (t.workspace / "other.txt").string());
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return t.ActiveEditor() && TestApp::Text(*t.ActiveEditor()) == "other\n"; }));
  t.ActiveEditor()->is_focused = true;
  t.Type(":");
  t.Type("q");
  t.Key(SDLK_RETURN);
  t.Frames(3);
  assert(t.Frames(2) == SDL_APP_CONTINUE);
}
REGISTER_TEST(test_events_vim_window_commands);

// --terminal: the window is a terminal; keys go to the shell, Ctrl+Shift+T opens another.
void test_events_terminal_only_window()
{
  TestApp t({}, "", {"--terminal"});
  t.Frames(3);
  RedactorWindow &w = t.Window();
  assert(t.app->terminal_only && w.layout.show_term);
  size_t terminals = w.terminals.size();
  t.Key(SDLK_T, (SDL_Keymod)(SDL_KMOD_CTRL | SDL_KMOD_SHIFT));
  t.Frames(2);
  assert(w.terminals.size() == terminals + 1);
  t.Key(SDLK_TAB, SDL_KMOD_CTRL);
  t.Type("echo hi");
  assert(t.Frames(3) == SDL_APP_CONTINUE);
}
REGISTER_TEST(test_events_terminal_only_window);

// The terminal's tab bar, as --terminal's title bar: its buttons are one
// size and share a center line inside it. The zoom buttons were taller
// than the bar and sat lower than the window's buttons.
void test_terminal_bar_buttons_line_up()
{
  TestApp t({}, "", {"--terminal"});
  t.Frames(3);
  RedactorWindow &w = t.Window();
  FocusElement *bar = w.focus.Get(w.titlebar_hash);
  assert(bar);

  const char *ids[] = {"new_term_tab", "term_split_btn", "term_zoom_in", "term_zoom_out",
                       "term_minimize", "term_maximize", "term_close_window"};
  Rect first = {};
  for (const char *id : ids) {
    FocusElement *button = w.focus.Get(Fnv64::HashStr(w.titlebar_hash, id));
    assert(button);
    Rect r = button->rect;
    if (first.w == 0) first = r;
    assert(std::fabs(r.w - first.w) < 0.5f && std::fabs(r.h - first.h) < 0.5f);
    assert(std::fabs((r.y + r.h / 2) - (first.y + first.h / 2)) < 0.5f);
    assert(r.y >= bar->rect.y - 0.5f && r.y + r.h <= bar->rect.y + bar->rect.h + 0.5f);
  }

  // The window's buttons: on macOS at the left, close first, before the
  // tabs; elsewhere at the right, after the terminal's, close last.
  auto x_of = [&](const char *id) { return w.focus.Get(Fnv64::HashStr(w.titlebar_hash, id))->rect.x; };
  F32 close = x_of("term_close_window"), minimize = x_of("term_minimize"), maximize = x_of("term_maximize");
#if defined(__APPLE__)
  assert(close < minimize && minimize < maximize);
  assert(maximize < x_of("new_term_tab"));
#else
  assert(minimize < maximize && maximize < close);
  assert(minimize > x_of("term_zoom_out"));
#endif
}
REGISTER_TEST(test_terminal_bar_buttons_line_up);

namespace {
// The element with ID `id` drawn last frame, under whichever parent: an
// element whose hash, chained with `id`, is another's.
FocusElement *_ElementWithId(RedactorWindow &w, const char *id)
{
  for (auto &[hash, el] : w.focus.elements) {
    auto it = w.focus.elements.find(Fnv64::HashStr(hash, id));
    if (it != w.focus.elements.end() && it->second.life_count >= 2) return &it->second;
  }
  return nullptr;
}

void _ClickId(TestApp &t, const char *id)
{
  RedactorWindow &w = t.Window();
  FocusElement *el = _ElementWithId(w, id);
  if (!el) printf("no element %s\n", id);
  assert(el);
  // Scrolled into view first: wheel steps over it until its bottom is in the window.
  F32 window_h = w.GetOutputSize().h / w.scale;
  for (int i = 0; i < 40 && el->rect.y + el->rect.h > window_h - 30; i++) {
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.windowID = t.WindowID();
    wheel.wheel.y = -1;
    wheel.wheel.mouse_x = el->rect.x + el->rect.w / 2;
    wheel.wheel.mouse_y = window_h / 2;
    t.Send(wheel);
    t.Frames(2);
    el = _ElementWithId(w, id);
    assert(el);
  }
  t.Click(el->rect.x + el->rect.w / 2, el->rect.y + el->rect.h / 2);
}
} // namespace

// Settings > Terminal: the size buttons step it by one, the font list sets the
// terminal's own font or goes back to the code font's; each is saved.
void test_settings_terminal_font()
{
  TestApp t;
  assert(t.Command("workbench.action.openSettings", 3));
  Config &config = t.app->config;
  assert(config.terminal_font.empty() && config.terminal_font_size == Config::DEFAULT_TERMINAL_FONT_SIZE);

  _ClickId(t, "terminal_font_size_up");
  assert(config.terminal_font_size == Config::DEFAULT_TERMINAL_FONT_SIZE + 1);
  _ClickId(t, "terminal_font_size_down");
  _ClickId(t, "terminal_font_size_down");
  assert(config.terminal_font_size == Config::DEFAULT_TERMINAL_FONT_SIZE - 1);
  assert(TestApp::ReadFile(Paths::UserConfigFile()).find("terminal_font_size = 19") != std::string::npos);

  // Line height in tenths, padding in steps of 2, from the font's own and none.
  _ClickId(t, "terminal_line_height_up");
  _ClickId(t, "terminal_line_height_up");
  assert(config.terminal_line_height == 1.2f);
  _ClickId(t, "terminal_line_height_down");
  assert(config.terminal_line_height == 1.1f);
  _ClickId(t, "terminal_padding_down");
  assert(config.terminal_padding == 0.0f);
  _ClickId(t, "terminal_padding_up");
  _ClickId(t, "terminal_padding_up");
  assert(config.terminal_padding == 4.0f);
  std::string saved = TestApp::ReadFile(Paths::UserConfigFile());
  assert(saved.find("terminal_line_height = 1.1") != std::string::npos);
  assert(saved.find("terminal_padding = 4") != std::string::npos);

  _ClickId(t, "font_row_terminal");
  assert(t.Window().settings_view.font_picker == SettingsView::FontPicker::TERMINAL);
  t.Frames(1);
  _ClickId(t, "font_default");
  assert(config.terminal_font == Config::BUNDLED_FONT_CODE);
  assert(t.Window().settings_view.font_picker == SettingsView::FontPicker::NONE);
  assert(TestApp::ReadFile(Paths::UserConfigFile()).find("terminal_font = ") != std::string::npos);

  // Back to the code font's, whatever that becomes.
  t.Frames(1);
  _ClickId(t, "font_row_terminal");
  t.Frames(1);
  _ClickId(t, "font_same_as_code");
  assert(config.terminal_font.empty());
}
REGISTER_TEST(test_settings_terminal_font);

// A --terminal window's Settings (it has no menu bar): Ctrl+, or the gear
// button shows them in place of the terminals, its Terminal section first and
// no editor settings; Escape goes back. Each control saves its setting.
void test_terminal_mode_settings()
{
  TestApp t({}, "", {"--terminal"});
  t.Frames(3);
  RedactorWindow &w = t.Window();
  Config &config = t.app->config;

  t.Key(SDLK_COMMA, SDL_KMOD_CTRL);
  t.Frames(2);
  assert(w.terminal_settings_open);
  assert(_ElementWithId(w, "terminal_cursor_bar") && !_ElementWithId(w, "toggle_word_wrap"));

  _ClickId(t, "terminal_cursor_bar");
  assert(config.terminal_cursor_style == "bar");
  _ClickId(t, "toggle_terminal_cursor_blink");
  assert(config.terminal_cursor_blink);
  _ClickId(t, "toggle_terminal_bold_is_bright");
  assert(config.terminal_bold_is_bright);
  _ClickId(t, "terminal_letter_spacing_up");
  assert(config.terminal_letter_spacing == 0.5f);
  _ClickId(t, "terminal_scrollback_up");
  assert(config.terminal_scrollback == 6000);
  _ClickId(t, "terminal_copy_clipboard");
  assert(config.terminal_copy_on_select == "clipboard");
#if defined(__APPLE__)
  _ClickId(t, "terminal_option_left");
  assert(config.terminal_option_as_alt == "left");
#endif

  // Colours: a preset from the list, on the running terminals at once
  _ClickId(t, "terminal_theme_row");
  t.Frames(1);
  _ClickId(t, "terminal_theme_nord");
  assert(config.terminal_theme == "nord" && !w.settings_view.terminal_theme_open);
  assert(w.terminals[0]->colorscheme.background == 0x2E3440FF);

  // The shell command: Enter saves it, split into words
  _ClickId(t, "Default shell");
  assert(w.settings_view.shell_input.focused);
  t.Type("/bin/zsh -l \"a b\"");
  t.Key(SDLK_RETURN);
  assert(!w.settings_view.shell_input.focused);
  assert((config.terminal_cmd == std::vector<std::string>{"/bin/zsh", "-l", "a b"}));
  // Word delimiters: Escape puts back what's saved
  _ClickId(t, "Double-click stops at blanks only");
  t.Type(";");
  t.Key(SDLK_ESCAPE);
  assert(w.terminal_settings_open && config.terminal_word_delimiters == Config::DEFAULT_TERMINAL_WORD_DELIMITERS);
  _ClickId(t, "Double-click stops at blanks only");
  t.Key(SDLK_END);  // the click put the cursor where it landed
  t.Type(";");
  t.Key(SDLK_RETURN);
  assert(config.terminal_word_delimiters == std::string(Config::DEFAULT_TERMINAL_WORD_DELIMITERS) + ";");

  std::string saved = TestApp::ReadFile(Paths::UserConfigFile());
  assert(saved.find("terminal_cursor_style = \"bar\"") != std::string::npos);
  assert(saved.find("terminal_theme = \"nord\"") != std::string::npos);
  assert(saved.find("terminal_scrollback = 6000") != std::string::npos);

  // Escape goes back to the terminals; the gear button opens them again
  t.Key(SDLK_ESCAPE);
  assert(!w.terminal_settings_open);
  t.Frames(1);
  _ClickId(t, "term_settings");
  assert(w.terminal_settings_open);
  _ClickId(t, "term_settings");
  assert(!w.terminal_settings_open);
}
REGISTER_TEST(test_terminal_mode_settings);

// Settings' shell command as one line and back.
void test_settings_shell_command_words()
{
  using V = std::vector<std::string>;
  assert((SettingsView::SplitCommand("  zsh   -l ") == V{"zsh", "-l"}));
  assert((SettingsView::SplitCommand("sh -c 'echo hi' \"\"") == V{"sh", "-c", "echo hi", ""}));
  assert(SettingsView::SplitCommand("").empty());
  for (const V &words : {V{"zsh", "-l"}, V{"sh", "-c", "echo \"hi\""}, V{"a b", ""}}) {
    assert(SettingsView::SplitCommand(SettingsView::JoinCommand(words)) == words);
  }
}
REGISTER_TEST(test_settings_shell_command_words);
