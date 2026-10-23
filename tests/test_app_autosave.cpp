// Autosave: files written without the user asking, after a pause in typing or
// when the window loses focus (#464).
#include "test_app.hpp"

namespace {

Editor *_OpenNotes(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.Frames(2);
  Editor *editor = t.ActiveEditor();
  editor->is_focused = true;
  return editor;
}

std::string _OnDisk(TestApp &t) { return TestApp::ReadFile(t.workspace / "notes.txt"); }

void _FocusLost(TestApp &t)
{
  SDL_Event e{};
  e.type = SDL_EVENT_WINDOW_FOCUS_LOST;
  e.window.windowID = t.WindowID();
  t.Send(e);
  t.Frames(2);
}

} // namespace

// After a delay with no edit the file is written; the delay starts over with
// each edit, and with the mode off nothing is written.
void test_app_autosave_after_delay()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *ed = _OpenNotes(t);
  auto &config = t.app->config.editor;

  // Off by default.
  t.Type("a");
  t.Frames(30);
  assert(ed->is_dirty && _OnDisk(t) == "hello\n");

  // On, but the delay is long: not yet.
  config.autosave = "after_delay";
  config.autosave_delay_ms = 100000;
  t.Type("b");
  t.Frames(30);
  assert(ed->is_dirty && _OnDisk(t) == "hello\n");

  // The delay shortened: written once it has passed with no edit.
  config.autosave_delay_ms = 50;
  assert(t.FramesUntil([&] { return !ed->is_dirty; }));
  assert(_OnDisk(t) == "abhello\n");

  // Every edit restarts the wait.
  config.autosave_delay_ms = 400;
  for (int i = 0; i < 4; i++) {
    t.Type("c");
    SDL_Delay(150);
    t.Frames(2);
    assert(ed->is_dirty && _OnDisk(t) == "abhello\n");
  }
  assert(t.FramesUntil([&] { return !ed->is_dirty; }, 1000));
  assert(_OnDisk(t) == "abcccchello\n");
}
REGISTER_TEST(test_app_autosave_after_delay);

// On focus change, every file with unsaved changes is written when the window
// loses focus, and nothing is when the mode is another one.
void test_app_autosave_on_focus_change()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *ed = _OpenNotes(t);
  auto &config = t.app->config.editor;

  t.Type("x");
  _FocusLost(t);
  assert(ed->is_dirty && _OnDisk(t) == "hello\n");  // off

  config.autosave = "after_delay";
  config.autosave_delay_ms = 100000;
  _FocusLost(t);
  assert(ed->is_dirty && _OnDisk(t) == "hello\n");  // another mode

  config.autosave = "on_focus_change";
  t.Frames(10);
  assert(ed->is_dirty && _OnDisk(t) == "hello\n");  // no timer in this mode
  _FocusLost(t);
  assert(!ed->is_dirty && _OnDisk(t) == "xhello\n");
}
REGISTER_TEST(test_app_autosave_on_focus_change);

// What autosave leaves alone: a file that changed on disk since it was read
// (a save would replace someone else's work), and the text it writes is the
// buffer as it is, not trimmed or formatted under the cursor.
void test_app_autosave_never_overwrites_or_rewrites()
{
  TestApp t({{"notes.txt", "hello\n"}}, "notes.txt");
  Editor *ed = _OpenNotes(t);
  auto &config = t.app->config.editor;
  config.autosave = "on_focus_change";
  config.trim_trailing_whitespace = true;
  config.insert_final_newline = true;

  // Written as typed: no trimming while the user may still be typing.
  ed->ReplaceLines(0, (I32)ed->buffer.lines.size(), "hello  ");
  _FocusLost(t);
  assert(!ed->is_dirty);
  assert(_OnDisk(t) == "hello  ");

  // Changed elsewhere meanwhile: left alone, and still unsaved.
  std::ofstream(t.workspace / "notes.txt", std::ios::binary) << "someone else's text\n";
  SDL_Delay(1100);  // modification times have a one-second grain on some filesystems
  std::ofstream(t.workspace / "notes.txt", std::ios::binary) << "someone else's text, again\n";
  ed->ReplaceLines(0, (I32)ed->buffer.lines.size(), "mine");
  _FocusLost(t);
  assert(ed->is_dirty);
  assert(_OnDisk(t) == "someone else's text, again\n");
}
REGISTER_TEST(test_app_autosave_never_overwrites_or_rewrites);

// The save settings are written to redactor.toml when they differ from the
// defaults and read back; a value that isn't one of the modes is refused.
void test_save_settings_config_round_trip()
{
  Config config;
  config.SetTheme("dark");
  config.font_ui = "assets/uifont.ttf";
  config.font_code = "assets/d2coding.ttf";
  config.editor.trim_trailing_whitespace = true;
  config.editor.insert_final_newline = true;
  config.editor.autosave = "after_delay";
  config.editor.autosave_delay_ms = 2500;

  std::string path = (std::filesystem::temp_directory_path() / "test_save_settings_config.toml").string();
  assert(config.Save(path));
  auto loaded = Config::Load(path);
  if (auto *error = std::get_if<Config::Error>(&loaded)) fprintf(stderr, "%s\n", error->c_str());
  assert(std::holds_alternative<Config>(loaded));
  const EditorConfig &editor = std::get<Config>(loaded).editor;
  assert(editor.trim_trailing_whitespace && editor.insert_final_newline);
  assert(editor.autosave == "after_delay" && editor.autosave_delay_ms == 2500);

  // The defaults are not written out.
  Config plain;
  plain.SetTheme("dark");
  plain.font_ui = config.font_ui;
  plain.font_code = config.font_code;
  assert(plain.Save(path));
  std::string text = TestApp::ReadFile(path);
  assert(text.find("autosave") == std::string::npos && text.find("trim_trailing") == std::string::npos);

  std::string error;
  Config bad;
  bad.editor.autosave = "sometimes";
  assert(!bad.Validate(error) && error.find("autosave") != std::string::npos);
  bad.editor.autosave = "on_focus_change";
  bad.editor.autosave_delay_ms = 5;
  assert(!bad.Validate(error) && error.find("autosave_delay_ms") != std::string::npos);
  bad.editor.autosave_delay_ms = 1000;
  assert(bad.Validate(error));
  std::filesystem::remove(path);
}
REGISTER_TEST(test_save_settings_config_round_trip);
