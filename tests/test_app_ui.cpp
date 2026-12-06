// The window's prompts, popups, menus and pickers (test_app.hpp): opened as a
// user would, answered with the keyboard, checked by what they did.
#include "test_app.hpp"
#include "Basics/Paths.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Redactor/Redactor_Views.hpp"

#include <algorithm>
#include <cstdlib>

namespace {

namespace fs = std::filesystem;

Editor *_Open(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.Frames(2);
  return t.ActiveEditor();
}

size_t _OpenTabs(TestApp &t)
{
  size_t tabs = 0;
  for (auto *leaf : t.Window().dock.GetAllLeaves()) tabs += leaf->tabs.size();
  return tabs;
}

// Centres of the elements with a pointer cursor drawn in the last frame, the
// last drawn last: a picker's rows and a modal's buttons are drawn over the
// rest of the window.
std::vector<std::pair<float, float>> _PointerCentres(TestApp &t)
{
  std::vector<std::pair<UZ, Rect>> drawn;
  for (const auto &[hash, el] : t.Window().focus.elements) {
    // Elements not drawn lately fade out over a few frames (life_count
    // counts down); those drawn in the last frame are at the top.
    if (el.pointer_cursor && el.life_count >= 2 && el.rect.w > 0 && el.rect.h > 0) drawn.push_back({el.order, el.rect});
  }
  std::sort(drawn.begin(), drawn.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
  std::vector<std::pair<float, float>> centres;
  for (const auto &[order, r] : drawn) centres.push_back({r.x + r.w / 2, r.y + r.h / 2});
  return centres;
}

// Clicks the top-most pointer element drawn: the last row of a picker or the
// last button of a modal.
void _ClickTopmost(TestApp &t)
{
  auto centres = _PointerCentres(t);
  assert(!centres.empty());
  t.Click(centres.back().first, centres.back().second);
}

// Clicks outside the modal or picker whose rows were drawn last frame, where
// its backdrop is drawn over the editor and the sidebar. The smallest
// interactive element out there is drawn under the backdrop, so the click
// must go to the backdrop (closing the modal), not to that element.
void _ClickBackdrop(TestApp &t)
{
  auto drawn = [](const FocusElement &el) { return el.interactive && el.life_count >= 2 && el.rect.w > 0 && el.rect.h > 0; };
  auto inside = [](const Rect &r, float x, float y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
  // The backdrop: the last drawn of the big interactive elements (over the
  // window's root, which is drawn first).
  F32 largest = 0;
  for (const auto &[hash, el] : t.Window().focus.elements) {
    if (drawn(el)) largest = std::max(largest, el.rect.w * el.rect.h);
  }
  const FocusElement *backdrop = nullptr;
  for (const auto &[hash, el] : t.Window().focus.elements) {
    if (drawn(el) && el.rect.w * el.rect.h >= largest / 2 && (!backdrop || el.order > backdrop->order)) backdrop = &el;
  }
  assert(backdrop != nullptr);
  // The smallest interactive element drawn under the backdrop, whose centre
  // is in no pointer element (a picker's or modal's rows).
  const FocusElement *best = nullptr;
  for (const auto &[hash, el] : t.Window().focus.elements) {
    if (!drawn(el) || el.order >= backdrop->order) continue;
    F32 cx = el.rect.x + el.rect.w / 2, cy = el.rect.y + el.rect.h / 2;
    bool on_row = false;
    for (const auto &[other_hash, other] : t.Window().focus.elements) {
      if (other.pointer_cursor && drawn(other) && inside(other.rect, cx, cy)) on_row = true;
    }
    if (on_row) continue;
    if (!best || el.rect.w * el.rect.h < best->rect.w * best->rect.h) best = &el;
  }
  assert(best != nullptr);
  t.Click(best->rect.x + best->rect.w / 2, best->rect.y + best->rect.h / 2);
}

// The offline fake language server, for .fake files (see test_app_lsp.cpp).
void _UseFakeLspServer()
{
  if (std::system("python3 --version > /dev/null 2>&1") != 0) TestSkip("no python3 for the fake language server");
  fs::path script = fs::path(__FILE__).parent_path() / "fake_lsp_server.py";
  fs::path config = Paths::UserConfigFile();
  fs::create_directories(config.parent_path());
  std::ofstream(config) << "[lsp.fake]\n"
                        << "command = [\"python3\", \"-I\", \"" << script.string() << "\"]\n"
                        << "extensions = [\".fake\"]\n"
                        << "language_id = \"fake\"\n";
}

// Starts a session on `program` with the offline fake adapter, the Debugger sidebar shown.
void _StartFakeDebugger(TestApp &t, const fs::path &program)
{
  if (std::system("python3 --version > /dev/null 2>&1") != 0) TestSkip("no python3 for the fake adapter");
  fs::path adapter = fs::path(__FILE__).parent_path() / "fake_dap_adapter.py";
  assert(t.Command("workbench.action.debug.openSidebar"));
  assert(t.app->dap.StartDebugging({"python3", "-I", adapter.string()}, program.string(), {}, program.parent_path().string()));
}

} // namespace

// The file tree's new file, new folder, rename and delete prompts.
void test_app_ui_file_prompts()
{
  TestApp t({{"keep.txt", "keep\n"}, {"old.txt", "old\n"}});
  RedactorWindow &w = t.Window();
  t.Frames(2);

  w.file_ops.create_open = true;
  w.file_ops.create_is_folder = false;
  w.file_ops.create_target_dir = t.workspace.string();
  w.file_ops.create_input.focused = true;
  t.Frames(1);
  t.Type("made.txt");
  t.Key(SDLK_RETURN);
  assert(!w.file_ops.create_open);
  assert(fs::exists(t.workspace / "made.txt"));

  w.file_ops.create_open = true;
  w.file_ops.create_is_folder = true;
  w.file_ops.create_input = TextInput{};
  w.file_ops.create_input.focused = true;
  t.Frames(1);
  t.Type("sub");
  t.Key(SDLK_RETURN);
  assert(fs::is_directory(t.workspace / "sub"));

  // Escape leaves the name prompt without doing anything.
  w.file_ops.create_open = true;
  w.file_ops.create_input = TextInput{};
  w.file_ops.create_input.focused = true;
  t.Type("never.txt");
  t.Key(SDLK_ESCAPE);
  assert(!w.file_ops.create_open && !fs::exists(t.workspace / "never.txt"));

  w.file_ops.rename_open = true;
  w.file_ops.rename_target = (t.workspace / "old.txt").string();
  w.file_ops.rename_input = TextInput{};
  w.file_ops.rename_input.focused = true;
  t.Frames(1);
  t.Type("new.txt");
  t.Key(SDLK_RETURN);
  assert(!fs::exists(t.workspace / "old.txt") && fs::exists(t.workspace / "new.txt"));

  // Delete asks first: "No" keeps the file, "Yes" removes it.
  w.file_ops.remove_open = true;
  w.file_ops.remove_target = (t.workspace / "keep.txt").string();
  w.popup_nav.selected = 1;
  t.Frames(2);
  t.Key(SDLK_RETURN);
  t.Frames(1);
  assert(!w.file_ops.remove_open && fs::exists(t.workspace / "keep.txt"));
  w.file_ops.remove_open = true;
  w.popup_nav.selected = 1;
  t.Frames(1);
  t.Key(SDLK_UP);
  t.Key(SDLK_RETURN);
  t.Frames(1);
  assert(!fs::exists(t.workspace / "keep.txt"));
}
REGISTER_TEST(test_app_ui_file_prompts);

// Closing a tab with unsaved changes asks; "No" keeps it, "Yes" drops the changes.
void test_app_ui_unsaved_tab_prompt()
{
  TestApp t({{"notes.txt", "saved\n"}}, "notes.txt");
  Editor *editor = _Open(t);
  t.Type("unsaved ");
  size_t tabs = _OpenTabs(t);
  assert(t.Command("workbench.action.closeTab"));
  assert(t.Window().unsaved.changes);
  t.Key(SDLK_ESCAPE);
  t.Frames(1);
  assert(!t.Window().unsaved.changes && _OpenTabs(t) == tabs);
  assert(editor->is_dirty);

  assert(t.Command("workbench.action.closeTab"));
  assert(t.Window().unsaved.changes);
  t.Key(SDLK_UP);  // to "Yes"
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(_OpenTabs(t) == tabs - 1);
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == "saved\n");
}
REGISTER_TEST(test_app_ui_unsaved_tab_prompt);

// Saving over a file changed on disk since it was opened asks what to do.
void test_app_ui_save_conflict_prompt()
{
  TestApp t({{"notes.txt", "original\n"}}, "notes.txt");
  Editor *editor = _Open(t);
  t.Type("mine ");
  std::ofstream(t.workspace / "notes.txt", std::ios::binary) << "theirs\n";
  t.Command("workbench.action.saveFile");
  assert(t.FramesUntil([&] { return t.Window().save_conflict != nullptr; }));
  t.Frames(2);
  // "Reload": their version, ours dropped.
  t.Window().popup_nav.selected = 1;
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(!t.Window().save_conflict);
  assert(TestApp::Text(*editor) == "theirs\n");
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == "theirs\n");
}
REGISTER_TEST(test_app_ui_save_conflict_prompt);

// The editor's right-click menu opens where clicked, and Escape closes it.
void test_app_ui_editor_context_menu()
{
  TestApp t({{"notes.txt", "some text here\n"}}, "notes.txt");
  Editor *editor = _Open(t);
  float x = editor->rect.x + editor->rect.w / 2, y = editor->rect.y + 10;
  SDL_Event move{};
  move.type = SDL_EVENT_MOUSE_MOTION;
  move.motion.windowID = t.WindowID();
  move.motion.x = x;
  move.motion.y = y;
  t.Send(move);
  t.Frames(1);
  for (bool down : {true, false}) {
    SDL_Event e{};
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.windowID = t.WindowID();
    e.button.button = SDL_BUTTON_RIGHT;
    e.button.down = down;
    e.button.clicks = 1;
    e.button.x = x;
    e.button.y = y;
    t.Send(e);
  }
  t.Frames(2);
  assert(t.Window().context_menu.open);
  t.Key(SDLK_ESCAPE);
  t.Frames(1);
  assert(!t.Window().context_menu.open);
}
REGISTER_TEST(test_app_ui_editor_context_menu);

// Symbols: the outline of a file in the sidebar, and the symbol picker over it.
void test_app_ui_outline_and_symbols()
{
  TestApp t({{"main.cpp",
              "struct Point { int x, y; };\n"
              "static int add(int a, int b) { return a + b; }\n"
              "int main() {\n  return add(1, 2);\n}\n"}},
            "main.cpp");
  _Open(t);
  assert(t.Command("outline.focus"));
  t.Frames(5);
  assert(t.Window().sidebar_view == SidebarViewKind::OUTLINE);
  assert(t.Command("workbench.action.gotoSymbol"));
  t.Frames(3);
  if (t.Window().symbol_picker.open) {
    t.Type("ma");
    t.Frames(2);
    t.Key(SDLK_DOWN);
    t.Key(SDLK_ESCAPE);
    assert(!t.Window().symbol_picker.open);
  }
  for (SidebarViewKind kind : {SidebarViewKind::DOCTOR, SidebarViewKind::DEBUGGER, SidebarViewKind::EXTENSIONS,
                               SidebarViewKind::SEARCH, SidebarViewKind::SETTINGS, SidebarViewKind::HOME}) {
    t.Window().sidebar_view = kind;
    assert(t.Frames(3) == SDL_APP_CONTINUE);
  }
}
REGISTER_TEST(test_app_ui_outline_and_symbols);

// The activity bar's entries: built-in views and extension panels in one
// configurable list, without the File Tree, Extensions and Settings.
void test_app_ui_sidebar_entries()
{
  TestApp t({{"notes.txt", "x\n"},
             {"plugins/bar-probe/plugin.toml",
              "[plugin]\nname = \"bar-probe\"\nversion = \"1.0.0\"\nmain = \"main.lua\"\n\n"
              "[[panels]]\nid = \"a\"\ntitle = \"Probe A\"\nrender = \"render\"\nicon = \"no-such-icon\"\n\n"
              "[[panels]]\nid = \"b\"\ntitle = \"Probe B\"\nrender = \"render\"\nicon = \"kanban\"\n"},
             {"plugins/bar-probe/main.lua", "function render() end\n"}},
            "notes.txt");
  _Open(t);
  t.app->ext_host.LoadDirectoryWithRegistry((t.workspace / "plugins").string(), &t.app->commands);
  RedactorWindow &w = t.Window();
  auto ids = [&] {
    std::vector<std::string> out;
    for (const SidebarEntry &e : SidebarEntries(w)) out.push_back(e.id);
    return out;
  };
  auto index = [&](const std::string &id) {
    std::vector<std::string> v = ids();
    return std::find(v.begin(), v.end(), id) - v.begin();
  };
  auto on_bar = [&](const std::string &id) {
    t.Frames(2);
    return std::any_of(w.activity_bar.begin(), w.activity_bar.end(), [&](const SidebarEntry &e) { return e.id == id; });
  };

  std::vector<std::string> v = ids();
  for (const char *fixed : {"file_tree", "extensions", "settings"}) {
    assert(std::find(v.begin(), v.end(), fixed) == v.end());
    assert(on_bar(fixed));
  }
  assert(v.front() == "outline");
  for (const SidebarEntry &e : SidebarEntries(w)) {
    if (e.id == "bar-probe/a") assert(e.icon == "img.icons.panel"); // unknown icon: the generic one
    if (e.id == "bar-probe/b") assert(e.icon == "img.icons.kanban" && e.kind == SidebarViewKind::PLUGIN_PANEL);
  }

  // Hidden: off the bar, still in the list.
  assert(on_bar("bar-probe/b"));
  SetSidebarEntryShown(w, "bar-probe/b", false);
  assert(!SidebarEntryShown(*t.app, "bar-probe/b") && !on_bar("bar-probe/b"));
  assert(index("bar-probe/b") < (ptrdiff_t)ids().size());
  SetSidebarEntryShown(w, "bar-probe/b", true);
  assert(on_bar("bar-probe/b"));

  // Moved: the whole order is saved, and the ends don't move further.
  ptrdiff_t b = index("bar-probe/b");
  MoveSidebarEntry(w, "bar-probe/b", -1);
  assert(index("bar-probe/b") == b - 1);
  assert(!t.app->config.sidebar_order.empty());
  MoveSidebarEntry(w, "outline", -1);
  assert(ids().front() == "outline");
  MoveSidebarEntry(w, "outline", 1);
  assert(index("outline") == 1);
  assert(t.Frames(2) == SDL_APP_CONTINUE);
}
REGISTER_TEST(test_app_ui_sidebar_entries);

// A plugin's quick pick: filtered as typed, picked with Enter, answered to the plugin.
void test_app_ui_plugin_quick_pick()
{
  TestApp t({{"notes.txt", "x\n"},
             {"plugins/pick-probe/plugin.toml",
              "[plugin]\nname = \"pick-probe\"\nversion = \"1.0.0\"\nmain = \"main.lua\"\n\n"
              "[[commands]]\nid = \"pickProbe.pick\"\ntitle = \"Pick Probe\"\nentry = \"pick\"\n"},
             {"plugins/pick-probe/main.lua",
              "local window = require(\"redactor.window\")\n"
              "function pick()\n"
              "  window.showQuickPick({\n"
              "    { id = \"build\", label = \"Build Project\", description = \"Compile\" },\n"
              "    { id = \"test\", label = \"Run Tests\", description = \"Check\" },\n"
              "  }, \"Pick a task\", function(id, label)\n"
              "    window.setStatusBarItem(\"picked\", id or \"cancelled\")\n"
              "  end)\n"
              "end\n"}},
            "notes.txt");
  _Open(t);
  t.app->ext_host.LoadDirectoryWithRegistry((t.workspace / "plugins").string(), &t.app->commands);
  assert(t.Command("pickProbe.pick"));
  t.Frames(2);
  assert(t.Window().plugin_quick_pick.open);
  t.Type("tests");
  t.Frames(2);
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return !ScriptHost::GetStatusBarItem("picked").empty(); }));
  assert(ScriptHost::GetStatusBarItem("picked") == "test");

  assert(t.Command("pickProbe.pick"));
  t.Frames(2);
  t.Key(SDLK_ESCAPE);
  assert(t.FramesUntil([&] { return ScriptHost::GetStatusBarItem("picked") == "cancelled"; }));
}
REGISTER_TEST(test_app_ui_plugin_quick_pick);

// The command palette: its key opens it, the query filters the commands, Enter
// runs the selected one; a query nothing matches runs nothing, Escape closes it.
void test_app_ui_command_palette_keys()
{
  TestApp t({{"notes.txt", "notes\n"}}, "notes.txt");
  _Open(t);
  RedactorWindow &w = t.Window();
  bool minimap = w.minimap.show;

  t.Key(SDLK_P, SDL_KMOD_CTRL | SDL_KMOD_SHIFT);
  t.Type("");  // the text event a shortcut's key leaves is dropped; SDL sends none
  assert(w.action_menu.open);
  t.Type("editor minimap");
  t.Frames(2);
  assert(w.action_menu.item_count >= 1);
  t.Key(SDLK_RETURN);
  assert(!w.action_menu.open && w.minimap.show != minimap);

  assert(t.Command("workbench.action.commandPalette"));
  t.Type("zzqx");
  t.Frames(2);
  assert(w.action_menu.open && w.action_menu.item_count == 0);
  bool after = w.minimap.show;
  t.Key(SDLK_RETURN);
  assert(w.action_menu.open && w.minimap.show == after);
  t.Key(SDLK_ESCAPE);
  assert(!w.action_menu.open);
}
REGISTER_TEST(test_app_ui_command_palette_keys);

// A palette row runs its command when clicked. A click outside the palette
// closes it without running the command it was filtered to.
void test_app_ui_command_palette_clicks()
{
  TestApp t({{"notes.txt", "notes\n"}}, "notes.txt");
  _Open(t);
  RedactorWindow &w = t.Window();
  bool minimap = w.minimap.show;

  assert(t.Command("workbench.action.commandPalette"));
  t.Type("editor minimap");
  t.Frames(2);
  _ClickTopmost(t);
  assert(!w.action_menu.open && w.minimap.show != minimap);

  assert(t.Command("workbench.action.commandPalette"));
  t.Type("editor minimap");
  t.Frames(2);
  bool before = w.minimap.show;
  _ClickBackdrop(t);
  assert(!w.action_menu.open && w.minimap.show == before);
}
REGISTER_TEST(test_app_ui_command_palette_clicks);

// A click outside a plugin's modal closes it, even where smaller interactive
// elements lie under the backdrop.
void test_app_ui_plugin_modal_backdrop_click()
{
  TestApp t({{"notes.txt", "notes\n"}}, "notes.txt");
  _Open(t);
  RedactorWindow *w = &t.Window();
  t.app->ext_host.show_plugin_modal(w, DeclarativeWidget::Modal("backdrop_modal", {DeclarativeWidget::Button("ok", "OK")}),
                                    WeakRef<UmkaRunner>{}, "onResult");
  t.Frames(2);
  assert(w->plugin_modal.open);
  _ClickBackdrop(t);
  assert(!w->plugin_modal.open);
}
REGISTER_TEST(test_app_ui_plugin_modal_backdrop_click);

// Ctrl+P opens the file switcher over the workspace's files: typing narrows
// them, Enter or a click opens the one picked, Escape leaves the file as it was.
void test_app_ui_quick_open()
{
  TestApp t({{"alpha.txt", "a\n"}, {"beta/gamma.txt", "g\n"}, {"delta.md", "d\n"}}, "alpha.txt");
  _Open(t);
  RedactorWindow &w = t.Window();
  auto file_name = [&] { return fs::path(t.ActiveEditor()->file_target.filename).filename().string(); };

  t.Key(SDLK_P, SDL_KMOD_CTRL);
  t.Type("");  // see the palette test: the shortcut's text event is dropped
  assert(w.file_switcher.open);
  t.Type("gam");
  t.Frames(2);
  assert(w.file_switcher.item_count == 1);
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(!w.file_switcher.open && file_name() == "gamma.txt");

  t.Key(SDLK_P, SDL_KMOD_CTRL);
  t.Type("");
  t.Type("zzz");
  t.Frames(2);
  assert(w.file_switcher.open && w.file_switcher.item_count == 0);
  t.Key(SDLK_RETURN);
  assert(w.file_switcher.open);
  t.Key(SDLK_ESCAPE);
  t.Frames(2);
  assert(!w.file_switcher.open && file_name() == "gamma.txt");

  // Empty query: every file, and Down and Up move the highlight among them.
  t.Key(SDLK_P, SDL_KMOD_CTRL);
  t.Type("");
  t.Frames(2);
  assert(w.file_switcher.item_count >= 3);  // the workspace's files, and the app's hidden databases
  t.Key(SDLK_DOWN);
  t.Key(SDLK_DOWN);
  assert(w.file_switcher.selected == 2);
  t.Key(SDLK_UP);
  assert(w.file_switcher.selected == 1);
  t.Key(SDLK_ESCAPE);
  assert(!w.file_switcher.open);

  assert(t.Command("workbench.action.toggleFuzzySwitcher"));
  t.Type("delta");
  t.Frames(2);
  _ClickTopmost(t);
  t.Frames(2);
  assert(!w.file_switcher.open && file_name() == "delta.md");
}
REGISTER_TEST(test_app_ui_quick_open);

// Go to Symbol (this file) and Go to Symbol in Workspace without a language
// server: the picker opens, says so, and has nothing to jump to.
void test_app_ui_symbol_pickers_without_server()
{
  TestApp t({{"notes.txt", "notes\n"}}, "notes.txt");
  _Open(t);
  RedactorWindow &w = t.Window();

  assert(t.Command("workbench.action.showAllSymbols"));
  t.Frames(2);
  assert(w.symbol_picker.open && w.symbol_picker.workspace && !w.symbol_picker.has_server);
  t.Key(SDLK_ESCAPE);
  assert(!w.symbol_picker.open);

  assert(t.Command("workbench.action.gotoSymbol"));
  t.Frames(2);
  assert(w.symbol_picker.open && !w.symbol_picker.workspace && !w.symbol_picker.has_server);
  t.Type("zz");
  t.Frames(2);
  t.Key(SDLK_RETURN);
  assert(w.symbol_picker.open);  // no symbol chosen, so it stays
  t.Key(SDLK_ESCAPE);
  assert(!w.symbol_picker.open);
}
REGISTER_TEST(test_app_ui_symbol_pickers_without_server);

// Insert Color: a typed hex is picked up, Enter inserts it; an invalid hex is
// flagged, and Escape closes without inserting.
void test_app_ui_insert_color_picker()
{
  TestApp t({{"notes.txt", "paint: \n"}}, "notes.txt");
  Editor *editor = _Open(t);
  RedactorWindow &w = t.Window();
  editor->cursor_a = editor->cursor_b = {0, 7};

  assert(t.Command("editor.action.insertColor"));
  t.Frames(2);
  assert(w.color_picker.open && w.color_picker.hex.focused);
  for (int i = 0; i < 7; i++) t.Key(SDLK_BACKSPACE);  // the current colour's "#RRGGBB"
  t.Type("#00ff00");
  t.Frames(2);
  assert(!w.color_picker.hex_invalid && RgbaToHex(w.color_picker.color) == "#00FF00");
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(!w.color_picker.open);
  assert(TestApp::Text(*editor) == "paint: #00FF00\n");

  assert(t.Command("editor.action.insertColor"));
  t.Frames(2);
  t.Type("zz");
  t.Frames(2);
  assert(w.color_picker.hex_invalid);
  t.Key(SDLK_ESCAPE);
  t.Frames(2);
  assert(!w.color_picker.open && TestApp::Text(*editor) == "paint: #00FF00\n");
}
REGISTER_TEST(test_app_ui_insert_color_picker);

// Edit Code with AI: its prompt opens over the selection, Enter with nothing
// typed sends nothing, Escape closes it and leaves the text alone.
void test_app_ui_ai_edit_prompt()
{
  TestApp t({{"notes.txt", "some text\n"}}, "notes.txt");
  Editor *editor = _Open(t);
  RedactorWindow &w = t.Window();

  assert(t.Command("editor.action.aiEdit"));
  t.Frames(2);
  assert(w.ai_edit.open && !w.ai_edit.is_generating && w.ai_edit.input.focused);
  t.Type("add a comment");
  t.Frames(2);
  assert(w.ai_edit.open && !w.ai_edit.is_generating && w.ai_edit.input.buf == "add a comment");
  t.Key(SDLK_ESCAPE);
  t.Frames(2);
  assert(!w.ai_edit.open && !w.ai_edit.is_generating);
  assert(TestApp::Text(*editor) == "some text\n");
}
REGISTER_TEST(test_app_ui_ai_edit_prompt);

// Enter in the AI edit prompt with nothing typed stays in the prompt: it must
// not fall through to the editor behind it.
void test_app_ui_ai_edit_empty_enter_stays_in_prompt()
{
  TestApp t({{"notes.txt", "some text\n"}}, "notes.txt");
  Editor *editor = _Open(t);
  RedactorWindow &w = t.Window();

  assert(t.Command("editor.action.aiEdit"));
  t.Frames(2);
  assert(w.ai_edit.open && w.ai_edit.input.buf.empty());
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(w.ai_edit.open && !w.ai_edit.is_generating);
  assert(TestApp::Text(*editor) == "some text\n");
}
REGISTER_TEST(test_app_ui_ai_edit_empty_enter_stays_in_prompt);

// While the AI edit prompt is open, a click in the editor under it must not
// let typing reach the buffer: the prompt keeps the keyboard, and the typed
// text goes to the prompt, not into the text the pending edit will replace.
void test_app_ui_ai_edit_click_keeps_keyboard_in_prompt()
{
  TestApp t({{"notes.txt", "some text\n"}}, "notes.txt");
  Editor *editor = _Open(t);
  RedactorWindow &w = t.Window();
  SDL_FRect r = {editor->rect.x, editor->rect.y, editor->rect.w, editor->rect.h};

  assert(t.Command("editor.action.aiEdit"));
  t.Frames(2);
  assert(w.ai_edit.open && w.ai_edit.input.focused);
  t.Click(r.x + r.w / 3, r.y + 10);
  t.Frames(2);
  assert(w.ai_edit.open);
  t.Type("zz");
  t.Frames(2);
  assert(TestApp::Text(*editor) == "some text\n");
  assert(w.ai_edit.input.buf == "zz");
}
REGISTER_TEST(test_app_ui_ai_edit_click_keeps_keyboard_in_prompt);

// Keys the prompt does not use (Ctrl+Z, an arrow) do not reach the editor
// behind it either.
void test_app_ui_ai_edit_other_keys_stay_out_of_editor()
{
  TestApp t({{"notes.txt", "some text\n"}}, "notes.txt");
  Editor *editor = _Open(t);
  RedactorWindow &w = t.Window();

  assert(t.Command("editor.action.aiEdit"));
  t.Frames(2);
  t.Type("abc");
  t.Frames(2);
  t.Key(SDLK_LEFT);
  t.Key(SDLK_Z, SDL_KMOD_CTRL);
  t.Frames(2);
  assert(w.ai_edit.open);
  assert(TestApp::Text(*editor) == "some text\n");
}
REGISTER_TEST(test_app_ui_ai_edit_other_keys_stay_out_of_editor);

// Show Hover Information shows the diagnostic on the cursor's line, a second
// press closes it, and moving the cursor closes it too.
void test_app_ui_hover_popup_diagnostic()
{
  _UseFakeLspServer();
  const char *source = "fn add(a, b)\nlet total = 42\nadd(total, 1)\nTODO: tidy up\nfn main()\n";
  TestApp t({{"main.fake", source}}, "main.fake");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *editor = t.ActiveEditor();
  editor->is_focused = true;
  assert(t.FramesUntil([&] {
    const std::vector<LspDiagnostic> *diags = editor->GetDiagnostics();
    return diags && !diags->empty();
  }, 3000));
  RedactorWindow &w = t.Window();

  editor->cursor_a = editor->cursor_b = {3, 0};
  t.Frames(2);
  assert(w.hover_popup_rect.w == 0);
  assert(t.Command("editor.action.hover"));
  t.Frames(3);
  assert(editor->show_hover && w.hover_popup_rect.w > 0 && w.hover_popup_rect.h > 0);
  assert(t.Command("editor.action.hover"));
  t.Frames(2);
  assert(!editor->show_hover && w.hover_popup_rect.w == 0);

  assert(t.Command("editor.action.hover"));
  t.Frames(2);
  assert(w.hover_popup_rect.w > 0);
  t.Key(SDLK_DOWN);  // off the diagnostic's line
  t.Frames(2);
  assert(!editor->show_hover && w.hover_popup_rect.w == 0);
}
REGISTER_TEST(test_app_ui_hover_popup_diagnostic);

// While paused in the debugger, hover shows the variable under the cursor, and
// nothing for a word that isn't one.
void test_app_ui_hover_popup_debugger_variable()
{
  TestApp t({{"prog.fake", "one\ntwo\ncount\nfour\nfive\nsix\n"}}, "prog.fake");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *editor = t.ActiveEditor();
  fs::path program = t.workspace / "prog.fake";
  RedactorWindow &w = t.Window();

  editor->cursor_a = editor->cursor_b = {2, 0};
  assert(t.Command("workbench.action.debug.toggleBreakpoint"));
  _StartFakeDebugger(t, program);
  DapService &dap = t.app->dap;
  assert(t.FramesUntil([&] {
    return dap.state == DapSessionState::PAUSED && !dap.variables.empty();
  }, 3000));

  editor->cursor_a = editor->cursor_b = {0, 0};  // on "one": not a variable
  t.Frames(1);
  assert(t.Command("editor.action.hover"));
  t.Frames(3);
  assert(editor->show_hover && w.hover_popup_rect.w == 0);

  editor->cursor_a = editor->cursor_b = {2, 2};  // on "count", which is one
  t.Frames(3);
  assert(w.hover_popup_rect.w > 0);
}
REGISTER_TEST(test_app_ui_hover_popup_debugger_variable);

// A plugin's modal: a button runs its closure, then the result handler with the
// button's id, and the modal closes.
void test_app_ui_plugin_modal_buttons()
{
  TestApp t({{"notes.txt", "x\n"},
             {"plugins/modal-probe/plugin.toml",
              "[plugin]\nname = \"modal-probe\"\nversion = \"1.0.0\"\nmain = \"main.lua\"\n\n"
              "[[commands]]\nid = \"modalProbe.ask\"\ntitle = \"Modal Probe\"\nentry = \"ask\"\n"},
             {"plugins/modal-probe/main.lua",
              "local ui = require(\"redactor.ui\")\n"
              "local window = require(\"redactor.window\")\n"
              "function ask()\n"
              "  ui.showModal({\n"
              "    title = \"Confirm\",\n"
              "    children = {\n"
              "      ui.text(\"Really?\"),\n"
              "      ui.button(\"Yes\", function() window.setStatusBarItem(\"clicked\", \"Yes\") end),\n"
              "      ui.button(\"No\", function() window.setStatusBarItem(\"clicked\", \"No\") end),\n"
              "    },\n"
              "  }, \"onAnswer\")\n"
              "end\n"
              "function onAnswer(id, value)\n"
              "  window.setStatusBarItem(\"answer\", id)\n"
              "end\n"}},
            "notes.txt");
  _Open(t);
  t.app->ext_host.LoadDirectoryWithRegistry((t.workspace / "plugins").string(), &t.app->commands);
  RedactorWindow &w = t.Window();

  assert(t.Command("modalProbe.ask"));
  t.Frames(2);
  assert(w.plugin_modal.open);
  _ClickTopmost(t);
  t.Frames(2);
  assert(!w.plugin_modal.open);
  assert(t.FramesUntil([&] { return ScriptHost::GetStatusBarItem("answer") == "No"; }));
  assert(ScriptHost::GetStatusBarItem("clicked") == "No");

  // The other button: "Yes" is drawn just under "No".
  assert(t.Command("modalProbe.ask"));
  t.Frames(2);
  assert(w.plugin_modal.open);
  auto buttons = _PointerCentres(t);
  assert(buttons.size() >= 2);
  t.Click(buttons[buttons.size() - 2].first, buttons[buttons.size() - 2].second);
  t.Frames(2);
  assert(!w.plugin_modal.open);
  assert(t.FramesUntil([&] { return ScriptHost::GetStatusBarItem("answer") == "Yes"; }));
  assert(ScriptHost::GetStatusBarItem("clicked") == "Yes");
}
REGISTER_TEST(test_app_ui_plugin_modal_buttons);

// A plugin's quick pick also matches descriptions, answers "nothing chosen"
// when Escape closes it, and does nothing on Enter when nothing matches.
void test_app_ui_plugin_quick_pick_filter()
{
  TestApp t({{"notes.txt", "x\n"},
             {"plugins/filter-probe/plugin.toml",
              "[plugin]\nname = \"filter-probe\"\nversion = \"1.0.0\"\nmain = \"main.lua\"\n\n"
              "[[commands]]\nid = \"filterProbe.pick\"\ntitle = \"Filter Probe\"\nentry = \"pick\"\n"},
             {"plugins/filter-probe/main.lua",
              "local window = require(\"redactor.window\")\n"
              "function pick()\n"
              "  window.showQuickPick({\n"
              "    { id = \"build\", label = \"Build Project\", description = \"Compile sources\" },\n"
              "    { id = \"test\", label = \"Run Tests\", description = \"Check behaviour\" },\n"
              "  }, \"Pick a task\", function(id, label)\n"
              "    window.setStatusBarItem(\"filtered\", id or \"cancelled\")\n"
              "  end)\n"
              "end\n"}},
            "notes.txt");
  _Open(t);
  t.app->ext_host.LoadDirectoryWithRegistry((t.workspace / "plugins").string(), &t.app->commands);
  RedactorWindow &w = t.Window();

  assert(t.Command("filterProbe.pick"));
  t.Frames(2);
  t.Type("sources");  // only in a description
  t.Frames(2);
  assert(w.plugin_quick_pick.open && w.plugin_quick_pick.item_count == 1);
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return !ScriptHost::GetStatusBarItem("filtered").empty(); }));
  assert(ScriptHost::GetStatusBarItem("filtered") == "build");

  assert(t.Command("filterProbe.pick"));
  t.Frames(2);
  t.Type("zzz");
  t.Frames(2);
  assert(w.plugin_quick_pick.open && w.plugin_quick_pick.item_count == 0);
  t.Key(SDLK_RETURN);
  assert(w.plugin_quick_pick.open);
  t.Key(SDLK_ESCAPE);
  assert(t.FramesUntil([&] { return ScriptHost::GetStatusBarItem("filtered") == "cancelled"; }));
}
REGISTER_TEST(test_app_ui_plugin_quick_pick_filter);

// A plugin asking for Git: the user is asked first. Deny (the default) keeps the
// plugin out; Allow lets it on.
void test_app_ui_git_consent_popup()
{
  TestApp t({{"notes.txt", "x\n"},
             {"plugins/git-deny/plugin.toml",
              "[plugin]\nname = \"git-deny\"\nversion = \"1.0.0\"\nmain = \"main.lua\"\npermissions = [\"git\"]\n\n"
              "[[commands]]\nid = \"gitDeny.status\"\ntitle = \"Git Deny\"\nentry = \"status\"\n"},
             {"plugins/git-deny/main.lua",
              "local git = require(\"redactor.git\")\n"
              "function status()\n"
              "  git.getStatus(1)\n"
              "end\n"},
             {"plugins/git-allow/plugin.toml",
              "[plugin]\nname = \"git-allow\"\nversion = \"1.0.0\"\nmain = \"main.lua\"\npermissions = [\"git\"]\n\n"
              "[[commands]]\nid = \"gitAllow.status\"\ntitle = \"Git Allow\"\nentry = \"status\"\n"},
             {"plugins/git-allow/main.lua",
              "local git = require(\"redactor.git\")\n"
              "function status()\n"
              "  git.getStatus(1)\n"
              "end\n"}},
            "notes.txt");
  _Open(t);
  t.app->ext_host.LoadDirectoryWithRegistry((t.workspace / "plugins").string(), &t.app->commands);
  RedactorWindow &w = t.Window();
  GitHost &git = t.app->ext_host.git;

  assert(t.Command("gitDeny.status"));
  t.Frames(2);
  assert(w.capability_consents.size() == 1 && w.capability_consents[0].plugin == "git-deny" &&
         w.capability_consents[0].cap == Capability::GIT);
  t.Key(SDLK_RETURN);  // "Deny" is selected by default
  t.Frames(2);
  assert(w.capability_consents.empty() && git.GrantOf("git-deny") == GitHost::Grant::DENIED);

  assert(t.Command("gitAllow.status"));
  t.Frames(2);
  assert(w.capability_consents.size() == 1 && w.capability_consents[0].plugin == "git-allow");
  w.popup_nav.selected = 0;  // "Allow"
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(w.capability_consents.empty() && git.GrantOf("git-allow") == GitHost::Grant::GRANTED);
}
REGISTER_TEST(test_app_ui_git_consent_popup);

// The save conflict's other answers: "Overwrite" saves our version over theirs,
// "Cancel" saves nothing and leaves both as they are.
void test_app_ui_save_conflict_overwrite_and_cancel()
{
  TestApp t({{"notes.txt", "original\n"}}, "notes.txt");
  Editor *editor = _Open(t);
  RedactorWindow &w = t.Window();

  t.Type("mine ");
  std::ofstream(t.workspace / "notes.txt", std::ios::binary) << "theirs\n";
  t.Command("workbench.action.saveFile");
  assert(t.FramesUntil([&] { return w.save_conflict != nullptr; }));
  t.Frames(2);
  w.popup_nav.selected = 0;  // "Overwrite"
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(!w.save_conflict);
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == "mine original\n");

  t.Type("again ");
  std::ofstream(t.workspace / "notes.txt", std::ios::binary) << "newer\n";
  t.Command("workbench.action.saveFile");
  assert(t.FramesUntil([&] { return w.save_conflict != nullptr; }));
  t.Frames(2);
  w.popup_nav.selected = 2;  // "Cancel"
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(!w.save_conflict);
  assert(TestApp::ReadFile(t.workspace / "notes.txt") == "newer\n");
  assert(TestApp::Text(*editor).find("again") != std::string::npos && editor->is_dirty);
}
REGISTER_TEST(test_app_ui_save_conflict_overwrite_and_cancel);

// Closing tabs one by one: each close leaves a neighbour active (never a tab
// already closed), the last close leaves an empty pane that still works, and
// a file can be opened again after.
void test_app_ui_close_tabs_down_to_none()
{
  TestApp t({{"a.txt", "a\n"}, {"b.txt", "b\n"}, {"c.txt", "c\n"}}, "a.txt");
  _Open(t);
  OpenFile(t.Window(), (t.workspace / "b.txt").string());
  OpenFile(t.Window(), (t.workspace / "c.txt").string());
  OpenFile(t.Window(), (t.workspace / "b.txt").string());   // the middle one active
  t.Frames(2);
  assert(TestApp::Text(*t.ActiveEditor()) == "b\n");

  size_t tabs = _OpenTabs(t);
  assert(t.Command("workbench.action.closeTab"));
  t.Frames(2);
  assert(_OpenTabs(t) == tabs - 1);
  std::string now = TestApp::Text(*t.ActiveEditor());
  assert(now == "a\n" || now == "c\n");

  while (t.ActiveEditor() && !t.ActiveEditor()->IsSpecialTab()) {
    assert(t.Command("workbench.action.closeTab"));
    t.Frames(2);
  }
  t.Type("x");                                              // nothing to type into: no crash
  t.Frames(2);
  OpenFile(t.Window(), (t.workspace / "a.txt").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && TestApp::Text(*t.ActiveEditor()) == "a\n"; }));
  assert(TestApp::ReadFile(t.workspace / "a.txt") == "a\n");
}
REGISTER_TEST(test_app_ui_close_tabs_down_to_none);
