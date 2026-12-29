// IME composition in a real window (test_app.hpp): a preedit event shows the
// composing text at the caret without touching the buffer, and committing it
// (text-input) clears the preedit and inserts the final text.
#include "test_app.hpp"

namespace {

Editor *_Open(TestApp &t, const std::string &file = "notes.txt")
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.Frames(2);
  Editor *editor = t.ActiveEditor();
  assert(std::filesystem::path(editor->file_target.filename).filename() == file);
  editor->is_focused = true;
  return editor;
}

void test_app_ime_preedit_shows_then_commits()
{
  TestApp t({{"notes.txt", ""}}, "notes.txt");
  Editor *ed = _Open(t);
  const std::string before = TestApp::Text(*ed);  // the empty file, as the buffer holds it

  // Start composing: the preedit is held on the editor, not inserted.
  t.Compose("ni");
  assert(t.ActiveEditor()->ime_preedit == "ni");
  assert(TestApp::Text(*t.ActiveEditor()) == before);  // buffer unchanged while composing

  // Update the composition.
  t.Compose("nihao");
  assert(t.ActiveEditor()->ime_preedit == "nihao");
  assert(TestApp::Text(*t.ActiveEditor()) == before);

  // Commit: text-input inserts the final characters and clears the preedit.
  t.Type("\xe4\xbd\xa0\xe5\xa5\xbd");  // 你好
  assert(t.ActiveEditor()->ime_preedit.empty());
  assert(TestApp::Text(*t.ActiveEditor()) == "\xe4\xbd\xa0\xe5\xa5\xbd" + before);

  // An empty editing event ends a composition without committing.
  t.Compose("x");
  assert(t.ActiveEditor()->ime_preedit == "x");
  t.Compose("");
  assert(t.ActiveEditor()->ime_preedit.empty());

  // Optional visual capture: when REDACTOR_IME_SHOT is set, type some text,
  // start composing after it, render, and save a screenshot for inspection.
  if (const char *shot_path = SDL_getenv("REDACTOR_IME_SHOT")) {
    t.Type("hello ");
    t.Compose("nihao");          // composing text should appear at the caret
    t.Frames(2);
    SDL_Surface *shot = t.Screenshot();
    SDL_SaveBMP(shot, shot_path);
    SDL_DestroySurface(shot);
  }
}
REGISTER_TEST(test_app_ime_preedit_shows_then_commits);

} // namespace
