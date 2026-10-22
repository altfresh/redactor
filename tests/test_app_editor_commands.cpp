#include "test_app.hpp"

// The editor, LSP and AI-edit commands, run by id as shortcuts and the
// palette run them. No language server runs for a .txt file, so the LSP
// requests are checked to be accepted and harmless.

static Editor *_OpenText(TestApp &t, const std::string &text = "hello world\nsecond line\n")
{
  t.Window();
  Editor *ed = nullptr;
  assert(t.FramesUntil([&] { return (ed = t.Window().GetEditor()) != nullptr; }));
  assert(TestApp::Text(*ed) == text);
  return ed;
}

// Find and Replace open the search bar in their mode; Find again, with the
// box focused, closes it.
void test_app_editor_commands_find_and_replace()
{
  TestApp t({{"a.txt", "hello world\nsecond line\n"}}, "a.txt");
  _OpenText(t);
  RedactorWindow &w = t.Window();
  assert(!w.search.show);

  assert(t.Command("editor.action.find"));
  assert(w.search.show && !w.search.replace_mode && w.search.buf.focused);
  assert(t.Command("editor.action.find"));
  assert(!w.search.show && !w.search.buf.focused);

  assert(t.Command("editor.action.replace"));
  assert(w.search.show && w.search.replace_mode);
  // Find again while the box is focused closes it, in replace mode too.
  assert(t.Command("editor.action.find"));
  assert(!w.search.show && !w.search.replace_mode);
}
REGISTER_TEST(test_app_editor_commands_find_and_replace);

// Rename opens its box with the word under the cursor.
void test_app_editor_commands_rename_prefills_word()
{
  TestApp t({{"a.txt", "hello world\n"}}, "a.txt");
  Editor *ed = _OpenText(t, "hello world\n");
  RedactorWindow &w = t.Window();
  ed->cursor_a = ed->cursor_b = {0, 7};  // inside "world"
  assert(!w.lsp_rename.open);
  assert(t.Command("editor.action.rename"));
  assert(w.lsp_rename.open);
  assert(w.lsp_rename.new_name_input.buf == "world");
  assert(w.lsp_rename.new_name_input.cursor == 5);
  assert(w.lsp_rename.new_name_input.focused);
}
REGISTER_TEST(test_app_editor_commands_rename_prefills_word);

// The LSP commands need an editor, and with one they leave the text alone
// when no server answers.
void test_app_editor_commands_lsp_requests()
{
  const char *ids[] = {
    "editor.action.format",         "editor.action.hover",         "editor.action.signatureHelp",
    "editor.action.goToDefinition", "editor.action.goToDeclaration", "editor.action.goToImplementation",
    "editor.action.goToTypeDefinition", "editor.action.findReferences", "editor.action.codeActions",
  };
  TestApp t({{"a.txt", "hello world\nsecond line\n"}}, "a.txt");
  Editor *ed = _OpenText(t);
  RedactorWindow &w = t.Window();
  assert(w.EditorHasKeys());
  for (const char *id : ids) {
    assert(t.Command(id));
    assert(TestApp::Text(*ed) == "hello world\nsecond line\n");
  }
  // Hover is a toggle: with the popup showing, the command hides it.
  ed->show_hover = true;
  assert(t.Command("editor.action.hover"));
  assert(!ed->show_hover);
}
REGISTER_TEST(test_app_editor_commands_lsp_requests);

// With no editor open the editor commands are refused.
void test_app_editor_commands_need_an_editor()
{
  TestApp t;
  assert(!t.Window().GetEditor());
  for (const char *id : {"editor.action.format", "editor.action.hover", "editor.action.rename",
                         "editor.action.goToDefinition", "editor.action.codeActions", "editor.action.acceptGhostText",
                         "editor.action.acceptGhostWord"}) {
    assert(!t.Command(id));
  }
  assert(!t.Window().lsp_rename.open);
}
REGISTER_TEST(test_app_editor_commands_need_an_editor);

// Accepting an inline suggestion inserts it, whole or a word at a time, and
// does nothing (and says so) when there is none. Trigger asks for a new one.
void test_app_editor_commands_ghost_text()
{
  TestApp t({{"a.txt", "x\n"}}, "a.txt");
  Editor *ed = _OpenText(t, "x\n");
  ed->cursor_a = ed->cursor_b = {0, 1};
  assert(!t.Command("editor.action.acceptGhostText"));
  assert(!t.Command("editor.action.acceptGhostWord"));

  ed->ghost_text = " foo bar";
  assert(t.Command("editor.action.acceptGhostWord"));
  assert(TestApp::Text(*ed) == "x foo\n");
  assert(ed->ghost_text == " bar");
  assert(t.Command("editor.action.acceptGhostText") );
  assert(TestApp::Text(*ed) == "x foo bar\n");
  assert(ed->ghost_text.empty());

  assert(t.Command("llm.triggerCompletion"));
  assert(ed->ghost_pending);
}
REGISTER_TEST(test_app_editor_commands_ghost_text);

// Back and Forward go to where the cursor was before a jump, and are harmless
// when there is nowhere to go.
void test_app_editor_commands_navigate_back_and_forward()
{
  TestApp t({{"a.txt", "one\n"}, {"b.txt", "two\n"}}, "a.txt");
  _OpenText(t, "one\n");
  RedactorWindow &w = t.Window();
  assert(t.Command("workbench.action.navigateBack"));     // nothing to go back to
  assert(t.Command("workbench.action.navigateForward"));  // nor forward
  assert(w.GetEditor()->file_target.filename == (t.workspace / "a.txt").string());

  w.PushNavLocation();
  OpenFile(w, (t.workspace / "b.txt").string());
  assert(t.FramesUntil([&] {
    return w.GetEditor() && w.GetEditor()->file_target.filename == (t.workspace / "b.txt").string();
  }));
  assert(t.Command("workbench.action.navigateBack"));
  assert(w.GetEditor()->file_target.filename == (t.workspace / "a.txt").string());
  assert(t.Command("workbench.action.navigateForward"));
  assert(w.GetEditor()->file_target.filename == (t.workspace / "b.txt").string());
}
REGISTER_TEST(test_app_editor_commands_navigate_back_and_forward);
