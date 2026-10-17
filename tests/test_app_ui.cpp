// The window's prompts, popups, menus and pickers (test_app.hpp): opened as a
// user would, answered with the keyboard, checked by what they did.
#include "test_app.hpp"
#include "Ext/UmkaHostApi.hpp"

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
  assert(t.FramesUntil([&] { return !UmkaHostApi::GetStatusBarItem("picked").empty(); }));
  assert(UmkaHostApi::GetStatusBarItem("picked") == "test");

  assert(t.Command("pickProbe.pick"));
  t.Frames(2);
  t.Key(SDLK_ESCAPE);
  assert(t.FramesUntil([&] { return UmkaHostApi::GetStatusBarItem("picked") == "cancelled"; }));
}
REGISTER_TEST(test_app_ui_plugin_quick_pick);
