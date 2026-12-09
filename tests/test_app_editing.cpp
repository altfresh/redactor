// Editing with the keyboard and mouse in a real window (test_app.hpp): what a
// key press does to the text and the cursors.
#include "test_app.hpp"

namespace {

// Opens `file` holding `text` and waits for its editor, focused.
Editor *_Open(TestApp &t, const std::string &file = "notes.txt")
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.Frames(2);
  Editor *editor = t.ActiveEditor();
  assert(std::filesystem::path(editor->file_target.filename).filename() == file);
  editor->is_focused = true;
  return editor;
}

void _At(Editor *editor, int line, int column)
{
  editor->cursor_a = {line, column};
  editor->cursor_b = editor->cursor_a;
}

void _Select(Editor *editor, int from_line, int from_column, int to_line, int to_column)
{
  editor->cursor_b = {from_line, from_column};
  editor->cursor_a = {to_line, to_column};
}

bool _CursorAt(const Editor *editor, int line, int column)
{
  bool ok = editor->cursor_a.line == line && editor->cursor_a.column == column;
  if (!ok) printf("cursor at %d:%d, expected %d:%d\n", editor->cursor_a.line, editor->cursor_a.column, line, column);
  return ok;
}

bool _TextIs(const Editor *editor, const std::string &expected)
{
  std::string text = TestApp::Text(*editor);
  if (text != expected) printf("text [%s], expected [%s]\n", text.c_str(), expected.c_str());
  return text == expected;
}

} // namespace

void test_app_editing_arrows_and_selection()
{
  TestApp t({{"notes.txt", "alpha beta\ngamma\n"}}, "notes.txt");
  Editor *ed = _Open(t);
  _At(ed, 0, 0);
  t.Key(SDLK_RIGHT);
  t.Key(SDLK_RIGHT);
  assert(_CursorAt(ed, 0, 2));
  t.Key(SDLK_DOWN);
  assert(_CursorAt(ed, 1, 2));
  t.Key(SDLK_END);
  assert(_CursorAt(ed, 1, 5));
  t.Key(SDLK_HOME);
  assert(_CursorAt(ed, 1, 0));
  t.Key(SDLK_UP);
  // Shift extends a selection; typing replaces it.
  t.Key(SDLK_RIGHT, SDL_KMOD_SHIFT);
  t.Key(SDLK_RIGHT, SDL_KMOD_SHIFT);
  t.Type("AL");
  assert(_TextIs(ed, "ALpha beta\ngamma\n"));
}
REGISTER_TEST(test_app_editing_arrows_and_selection);

void test_app_editing_delete_backspace_return()
{
  TestApp t({{"notes.txt", "one\ntwo\n"}}, "notes.txt");
  Editor *ed = _Open(t);
  _At(ed, 0, 3);
  t.Key(SDLK_DELETE);  // joins the lines
  assert(_TextIs(ed, "onetwo\n"));
  t.Key(SDLK_RETURN);
  assert(_TextIs(ed, "one\ntwo\n"));
  assert(_CursorAt(ed, 1, 0));
  t.Key(SDLK_BACKSPACE);
  assert(_TextIs(ed, "onetwo\n"));
  _Select(ed, 0, 0, 0, 3);
  t.Key(SDLK_BACKSPACE);
  assert(_TextIs(ed, "two\n"));
  _Select(ed, 0, 1, 0, 3);
  t.Key(SDLK_DELETE);
  assert(_TextIs(ed, "t\n"));
}
REGISTER_TEST(test_app_editing_delete_backspace_return);

// In code, brackets and quotes come in pairs, Enter between braces indents,
// and Backspace in an empty pair removes both.
void test_app_editing_pairs_and_indent()
{
  TestApp t({{"main.cpp", "int main() \n"}}, "main.cpp");
  Editor *ed = _Open(t, "main.cpp");
  _At(ed, 0, 11);
  t.Type("{");
  assert(_TextIs(ed, "int main() {}\n"));
  assert(_CursorAt(ed, 0, 12));
  t.Key(SDLK_RETURN);
  std::string text = TestApp::Text(*ed);
  assert(text.rfind("int main() {\n", 0) == 0);
  assert(text.find("\n}") != std::string::npos);  // the closer on its own line
  assert(ed->cursor_a.line == 1 && ed->cursor_a.column > 0);  // indented
  t.Type("f(");           // "f()", the cursor between them
  t.Key(SDLK_BACKSPACE);  // the empty pair goes, both brackets
  t.Type("x)");           // no ")" left to step over, so it's typed
  std::string after = TestApp::Text(*ed);
  assert(after.find("fx)") != std::string::npos);
  assert(after.find("fx))") == std::string::npos);
}
REGISTER_TEST(test_app_editing_pairs_and_indent);

// Enter keeps the line's indentation in any file, with or without a language
// server (#457); brackets add a level only where the language is known.
void test_app_editing_enter_keeps_indent_without_a_server()
{
  TestApp t({{"notes.txt", "  foo\n  {\n    bar\n"}}, "notes.txt");
  Editor *ed = _Open(t);
  assert(!ed->GetLSP());

  _At(ed, 0, 5);
  t.Key(SDLK_RETURN);
  t.Type("x");
  assert(_TextIs(ed, "  foo\n  x\n  {\n    bar\n"));
  assert(_CursorAt(ed, 1, 3));

  // Plain text has no brackets rule: an opening brace adds nothing.
  _At(ed, 2, 3);
  t.Key(SDLK_RETURN);
  t.Type("y");
  assert(_TextIs(ed, "  foo\n  x\n  {\n  y\n    bar\n"));

  // Pressed inside the indentation, only what is left of the cursor carries over.
  _At(ed, 4, 2);
  t.Key(SDLK_RETURN);
  t.Type("z");
  assert(_TextIs(ed, "  foo\n  x\n  {\n  y\n  \n  z  bar\n"));
  assert(_CursorAt(ed, 5, 3));
}
REGISTER_TEST(test_app_editing_enter_keeps_indent_without_a_server);

// A file type the editor knows but has no language server for still indents
// after an opening bracket.
void test_app_editing_enter_indents_after_bracket_in_a_known_language()
{
  TestApp t({{"data.json", "{\n"}}, "data.json");
  Editor *ed = _Open(t, "data.json");
  assert(ed->extension && !ed->GetLSP());
  std::string unit = ed->doc_info.indent_style == DocIndentStyle::SPACES ? std::string(ed->doc_info.indent_size, ' ') : "\t";
  _At(ed, 0, 1);
  t.Key(SDLK_RETURN);
  t.Type("x");
  assert(_TextIs(ed, "{\n" + unit + "x\n"));
}
REGISTER_TEST(test_app_editing_enter_indents_after_bracket_in_a_known_language);

// Ctrl+Backspace and Ctrl+Delete take the word before or after the cursor,
// run into the neighbouring line at a line's edge, take a selection as it is,
// act at every cursor, and undo in one step (#458).
void test_app_editing_delete_word()
{
  TestApp t({{"notes.txt", "foo bar\nbaz\n"}}, "notes.txt");
  Editor *ed = _Open(t);

  _At(ed, 0, 7);
  t.Key(SDLK_BACKSPACE, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "foo \nbaz\n"));
  assert(_CursorAt(ed, 0, 4));
  assert(t.Command("editor.action.undo"));
  assert(_TextIs(ed, "foo bar\nbaz\n"));

  _At(ed, 0, 0);
  t.Key(SDLK_DELETE, SDL_KMOD_CTRL);
  assert(_TextIs(ed, " bar\nbaz\n"));
  assert(_CursorAt(ed, 0, 0));
  assert(t.Command("editor.action.undo"));

  // At the start of a line it joins with the one above; at the end, the one below.
  _At(ed, 1, 0);
  t.Key(SDLK_BACKSPACE, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "foo barbaz\n"));
  assert(t.Command("editor.action.undo"));
  _At(ed, 0, 7);
  t.Key(SDLK_DELETE, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "foo barbaz\n"));
  assert(_CursorAt(ed, 0, 7));
  assert(t.Command("editor.action.undo"));
  assert(_TextIs(ed, "foo bar\nbaz\n"));

  // Nothing before the start of the file, nothing after its end.
  _At(ed, 0, 0);
  t.Key(SDLK_BACKSPACE, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "foo bar\nbaz\n"));
  _At(ed, 2, 0);
  t.Key(SDLK_DELETE, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "foo bar\nbaz\n"));

  // A selection goes as it is, not a word more.
  _Select(ed, 0, 1, 0, 6);
  t.Key(SDLK_BACKSPACE, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "fr\nbaz\n"));
}
REGISTER_TEST(test_app_editing_delete_word);

void test_app_editing_delete_word_at_every_cursor()
{
  TestApp t({{"notes.txt", "foo bar\nbaz qux\n"}}, "notes.txt");
  Editor *ed = _Open(t);
  _At(ed, 0, 7);
  ed->extra_cursors.push_back({{1, 7}, {1, 7}});
  t.Key(SDLK_BACKSPACE, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "foo \nbaz \n"));
}
REGISTER_TEST(test_app_editing_delete_word_at_every_cursor);

// Shift+Alt+Down / Up copy the cursor's lines (or the selected ones) below or
// above; below, the cursor goes with the copy. One undo step each (#462).
void test_app_editing_duplicate_lines()
{
  TestApp t({{"notes.txt", "a\nb\nc\n"}}, "notes.txt");
  Editor *ed = _Open(t);

  _At(ed, 1, 1);
  t.Key(SDLK_DOWN, SDL_KMOD_SHIFT | SDL_KMOD_ALT);
  assert(_TextIs(ed, "a\nb\nb\nc\n"));
  assert(_CursorAt(ed, 2, 1));
  t.Key(SDLK_UP, SDL_KMOD_SHIFT | SDL_KMOD_ALT);
  assert(_TextIs(ed, "a\nb\nb\nb\nc\n"));
  assert(_CursorAt(ed, 2, 1));
  assert(t.Command("editor.action.undo"));
  assert(_TextIs(ed, "a\nb\nb\nc\n"));
  assert(t.Command("editor.action.undo"));
  assert(_TextIs(ed, "a\nb\nc\n"));

  // A selection copies every line it touches, and stays selected on the copy.
  _Select(ed, 0, 1, 1, 1);
  t.Key(SDLK_DOWN, SDL_KMOD_SHIFT | SDL_KMOD_ALT);
  assert(_TextIs(ed, "a\nb\na\nb\nc\n"));
  assert(ed->cursor_b.line == 2 && ed->cursor_a.line == 3);

  // The last line, which has no line break of its own.
  ed->ReplaceLines(0, (I32)ed->buffer.lines.size(), "a\nb");
  _At(ed, 1, 0);
  t.Key(SDLK_DOWN, SDL_KMOD_SHIFT | SDL_KMOD_ALT);
  assert(_TextIs(ed, "a\nb\nb"));
}
REGISTER_TEST(test_app_editing_duplicate_lines);

// Ctrl+Shift+K deletes the cursor's lines (or the selected ones); the cursor
// stays at its column on the line that takes their place.
void test_app_editing_delete_lines()
{
  TestApp t({{"notes.txt", "one\ntwo\nthree\nfour\n"}}, "notes.txt");
  Editor *ed = _Open(t);

  _At(ed, 1, 2);
  t.Key(SDLK_K, SDL_KMOD_CTRL | SDL_KMOD_SHIFT);
  assert(_TextIs(ed, "one\nthree\nfour\n"));
  assert(_CursorAt(ed, 1, 2));
  assert(t.Command("editor.action.undo"));
  assert(_TextIs(ed, "one\ntwo\nthree\nfour\n"));

  _Select(ed, 1, 1, 2, 2);
  t.Key(SDLK_K, SDL_KMOD_CTRL | SDL_KMOD_SHIFT);
  assert(_TextIs(ed, "one\nfour\n"));

  // The last line takes its line break with it; the cursor moves up.
  ed->ReplaceLines(0, (I32)ed->buffer.lines.size(), "a\nb\nc");
  _At(ed, 2, 1);
  t.Key(SDLK_K, SDL_KMOD_CTRL | SDL_KMOD_SHIFT);
  assert(_TextIs(ed, "a\nb"));
  assert(_CursorAt(ed, 1, 1));

  // The only line leaves an empty one.
  ed->ReplaceLines(0, (I32)ed->buffer.lines.size(), "x");
  _At(ed, 0, 0);
  t.Key(SDLK_K, SDL_KMOD_CTRL | SDL_KMOD_SHIFT);
  assert(_TextIs(ed, ""));
}
REGISTER_TEST(test_app_editing_delete_lines);

// Ctrl+Enter opens a line below and Ctrl+Shift+Enter one above, wherever the
// cursor is in its line, with the line's indentation. In an SQL query editor
// Ctrl+Enter stays "run the query".
void test_app_editing_insert_line_below_and_above()
{
  TestApp t({{"notes.txt", "    x y\nz\n"}}, "notes.txt");
  Editor *ed = _Open(t);

  _At(ed, 0, 5);
  t.Key(SDLK_RETURN, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "    x y\n    \nz\n"));
  assert(_CursorAt(ed, 1, 4));
  assert(t.Command("editor.action.undo"));
  assert(_TextIs(ed, "    x y\nz\n"));

  _At(ed, 0, 5);
  t.Key(SDLK_RETURN, SDL_KMOD_CTRL | SDL_KMOD_SHIFT);
  assert(_TextIs(ed, "    \n    x y\nz\n"));
  assert(_CursorAt(ed, 0, 4));

  _At(ed, 2, 0);
  t.Key(SDLK_RETURN, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "    \n    x y\nz\n\n"));
  assert(_CursorAt(ed, 3, 0));

  // In an SQL query editor the key belongs to the query.
  ed->is_sql_scratch = true;
  _At(ed, 0, 0);
  t.Key(SDLK_RETURN, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "    \n    x y\nz\n\n"));
}
REGISTER_TEST(test_app_editing_insert_line_below_and_above);

// Save can trim trailing whitespace and end the file with a newline, as
// settings; the cursor stays put, and one undo brings the text back (#465).
void test_app_editing_save_trims_and_ends_with_newline()
{
  TestApp t({{"notes.txt", "a  \n\tb\t \nc"}}, "notes.txt");
  Editor *ed = _Open(t);
  auto on_disk = [&] { return TestApp::ReadFile(t.workspace / "notes.txt"); };

  // Off: the text is saved as it is.
  assert(t.Command("workbench.action.saveFile"));
  assert(on_disk() == "a  \n\tb\t \nc");

  t.app->config.editor.trim_trailing_whitespace = true;
  _At(ed, 0, 3);  // inside the whitespace that goes
  assert(t.Command("workbench.action.saveFile"));
  assert(on_disk() == "a\n\tb\nc");
  assert(_TextIs(ed, "a\n\tb\nc"));
  assert(!ed->is_dirty);
  assert(_CursorAt(ed, 0, 1));
  assert(t.Command("editor.action.undo"));
  assert(_TextIs(ed, "a  \n\tb\t \nc"));

  // The final newline, on its own: added once, never doubled.
  t.app->config.editor.trim_trailing_whitespace = false;
  t.app->config.editor.insert_final_newline = true;
  assert(t.Command("workbench.action.saveFile"));
  assert(on_disk() == "a  \n\tb\t \nc\n");
  assert(t.Command("workbench.action.saveFile"));
  assert(on_disk() == "a  \n\tb\t \nc\n");

  // Both: a last line of only whitespace becomes the final newline itself.
  t.app->config.editor.trim_trailing_whitespace = true;
  ed->ReplaceLines(0, (I32)ed->buffer.lines.size(), "a\n   ");
  assert(t.Command("workbench.action.saveFile"));
  assert(on_disk() == "a\n");

  // An empty file stays empty.
  ed->ReplaceLines(0, (I32)ed->buffer.lines.size(), "");
  assert(t.Command("workbench.action.saveFile"));
  assert(on_disk() == "");
}
REGISTER_TEST(test_app_editing_save_trims_and_ends_with_newline);

// Other line endings are kept, and the transforms touch nothing else.
void test_app_editing_save_transforms_keep_crlf()
{
  TestApp t({{"dos.txt", "a \r\nb\r\nc"}}, "dos.txt");
  Editor *ed = _Open(t, "dos.txt");
  t.app->config.editor.trim_trailing_whitespace = true;
  t.app->config.editor.insert_final_newline = true;
  assert(t.Command("workbench.action.saveFile"));
  assert(TestApp::ReadFile(t.workspace / "dos.txt") == "a\r\nb\r\nc\r\n");
  assert(_TextIs(ed, "a\nb\nc\n"));
}
REGISTER_TEST(test_app_editing_save_transforms_keep_crlf);

// A .editorconfig over the file sets its indentation and line endings when it
// opens, and what a save does to the text, ahead of the settings (#465).
void test_app_editing_editorconfig_applies()
{
  TestApp t({{".editorconfig", "root = true\n[*.txt]\nindent_style = tab\nend_of_line = crlf\n"
                               "trim_trailing_whitespace = true\ninsert_final_newline = true\n"
                               "[*.md]\ntrim_trailing_whitespace = false\n[*.py]\nindent_style = space\nindent_size = 2\n"},
             {"a.txt", "x  \ny"}, {"b.md", "x  \n"}, {"c.py", "pass\n"}}, "a.txt");
  Editor *ed = _Open(t, "a.txt");
  auto on_disk = [&](const char *name) { return TestApp::ReadFile(t.workspace / name); };

  // Opened: tabs and CRLF, whatever the (LF, unindented) text suggested.
  assert(ed->doc_info.indent_style == DocIndentStyle::TABS);
  assert(ed->doc_info.line_ending == DocLineEndings::CRLF);
  assert(_TextIs(ed, "x  \ny"));
  // Saved: the file's own rules, with the settings both off.
  assert(!t.app->config.editor.trim_trailing_whitespace && !t.app->config.editor.insert_final_newline);
  assert(t.Command("workbench.action.saveFile"));
  assert(on_disk("a.txt") == "x\r\ny\r\n");

  // A section can switch a setting off that the settings turn on.
  t.app->config.editor.trim_trailing_whitespace = true;
  OpenFile(t.Window(), (t.workspace / "b.md").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->file_target.filename == (t.workspace / "b.md").string(); }));
  Editor *md = t.ActiveEditor();
  md->is_focused = true;
  t.Type("y");
  assert(t.Command("workbench.action.saveFile"));
  assert(on_disk("b.md") == "yx  \n");

  // Indentation by spaces, two a level.
  OpenFile(t.Window(), (t.workspace / "c.py").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->file_target.filename == (t.workspace / "c.py").string(); }));
  Editor *py = t.ActiveEditor();
  py->is_focused = true;
  assert(py->doc_info.indent_style == DocIndentStyle::SPACES && py->doc_info.indent_size == 2);
  _At(py, 0, 0);
  t.Key(SDLK_TAB);
  assert(_TextIs(py, "  pass\n"));

  // Edited while open: the next save follows it.
  std::ofstream(t.workspace / ".editorconfig", std::ios::binary) << "root = true\n[*.md]\ntrim_trailing_whitespace = true\n";
  OpenFile(t.Window(), (t.workspace / "b.md").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->file_target.filename == (t.workspace / "b.md").string(); }));
  t.ActiveEditor()->is_focused = true;
  t.Type("z");
  assert(t.Command("workbench.action.saveFile"));
  assert(on_disk("b.md") == "yzx\n");
}
REGISTER_TEST(test_app_editing_editorconfig_applies);

// Ctrl+] and Ctrl+[ indent and outdent whole lines, wherever the cursor is in
// them, over the cursor's line or the selected ones (#463).
void test_app_editing_indent_and_outdent_shortcuts()
{
  TestApp t({{"notes.txt", "a\n\nb\n"}}, "notes.txt");
  Editor *ed = _Open(t);
  std::string unit = ed->doc_info.indent_style == DocIndentStyle::SPACES ? std::string(ed->doc_info.indent_size, ' ') : "\t";

  _At(ed, 0, 1);
  t.Key(SDLK_RIGHTBRACKET, SDL_KMOD_CTRL);
  assert(_TextIs(ed, unit + "a\n\nb\n"));
  assert(_CursorAt(ed, 0, 1 + (int)unit.size()));       // stays on the same character
  t.Key(SDLK_RIGHTBRACKET, SDL_KMOD_CTRL);
  assert(_TextIs(ed, unit + unit + "a\n\nb\n"));
  t.Key(SDLK_LEFTBRACKET, SDL_KMOD_CTRL);
  t.Key(SDLK_LEFTBRACKET, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "a\n\nb\n"));
  assert(_CursorAt(ed, 0, 1));
  t.Key(SDLK_LEFTBRACKET, SDL_KMOD_CTRL);  // nothing left to take off
  assert(_TextIs(ed, "a\n\nb\n"));

  // A selection: every line it touches, the empty ones left empty; one undo.
  _Select(ed, 0, 0, 2, 1);
  t.Key(SDLK_RIGHTBRACKET, SDL_KMOD_CTRL);
  assert(_TextIs(ed, unit + "a\n\n" + unit + "b\n"));
  assert(t.Command("editor.action.undo"));
  assert(_TextIs(ed, "a\n\nb\n"));
}
REGISTER_TEST(test_app_editing_indent_and_outdent_shortcuts);

// Ctrl+Shift+\ goes to the bracket matching the one at the cursor, ending
// just outside the pair; with no bracket there it does nothing (#466).
void test_app_editing_jump_to_matching_bracket()
{
  TestApp t({{"notes.txt", "f(a(b)c)\n{\n  x\n}\nplain\n"}}, "notes.txt");
  Editor *ed = _Open(t);
  const SDL_Keymod jump = SDL_KMOD_CTRL | SDL_KMOD_SHIFT;

  _At(ed, 0, 1);                                  // on the outer (
  t.Key(SDLK_BACKSLASH, jump);
  assert(_CursorAt(ed, 0, 8));                    // after the outer )
  t.Key(SDLK_BACKSLASH, jump);
  assert(_CursorAt(ed, 0, 1));                    // back, before the (
  _At(ed, 0, 3);                                  // the inner pair
  t.Key(SDLK_BACKSLASH, jump);
  assert(_CursorAt(ed, 0, 6));
  _At(ed, 0, 2);                                  // just after a ( counts as on it
  t.Key(SDLK_BACKSLASH, jump);
  assert(_CursorAt(ed, 0, 8));

  _At(ed, 1, 0);                                  // across lines
  t.Key(SDLK_BACKSLASH, jump);
  assert(_CursorAt(ed, 3, 1));

  _At(ed, 4, 2);                                  // no bracket here
  t.Key(SDLK_BACKSLASH, jump);
  assert(_CursorAt(ed, 4, 2));
  assert(ed->cursor_a.line == ed->cursor_b.line && ed->cursor_a.column == ed->cursor_b.column);
}
REGISTER_TEST(test_app_editing_jump_to_matching_bracket);

// Folding from the keyboard: fold the innermost block at the cursor (then the
// one around it), unfold it again, fold or unfold everything; the cursor is
// never left inside a folded block (#467).
void test_app_editing_fold_shortcuts()
{
  TestApp t({{"main.cpp", "void f() {\n  if (x) {\n    y();\n  }\n  z();\n}\n"}}, "main.cpp");
  Editor *ed = _Open(t, "main.cpp");
  assert(t.FramesUntil([&] { return ed->fold_ranges.size() >= 2; }));
  const SDL_Keymod ctrl_shift = SDL_KMOD_CTRL | SDL_KMOD_SHIFT;

  _At(ed, 2, 4);                                   // inside the inner block
  t.Key(SDLK_LEFTBRACKET, ctrl_shift);
  assert(ed->folded_lines == std::set<I32>({1}));
  assert(ed->cursor_a.line == 1 && ed->cursor_b.line == 1);  // out of the folded lines
  t.Key(SDLK_LEFTBRACKET, ctrl_shift);             // the inner one is folded: the next one out
  assert(ed->folded_lines == std::set<I32>({0, 1}));
  assert(ed->cursor_a.line == 0);

  t.Key(SDLK_RIGHTBRACKET, ctrl_shift);            // unfolds the one at the cursor
  assert(ed->folded_lines == std::set<I32>({1}));
  _At(ed, 1, 0);
  t.Key(SDLK_RIGHTBRACKET, ctrl_shift);
  assert(ed->folded_lines.empty());
  t.Key(SDLK_RIGHTBRACKET, ctrl_shift);            // nothing folded: nothing happens
  assert(ed->folded_lines.empty());

  // All of them: Ctrl+K Ctrl+0 and Ctrl+K Ctrl+J.
  _At(ed, 4, 2);
  t.Key(SDLK_K, SDL_KMOD_CTRL);
  t.Key(SDLK_0, SDL_KMOD_CTRL);
  assert(ed->folded_lines == std::set<I32>({0, 1}));
  assert(ed->cursor_a.line == 0);
  t.Key(SDLK_K, SDL_KMOD_CTRL);
  t.Key(SDLK_J, SDL_KMOD_CTRL);
  assert(ed->folded_lines.empty());

  // A line outside any block: nothing to fold.
  ed->ReplaceLines(0, (I32)ed->buffer.lines.size(), "int x;\nint y;\n");
  assert(t.FramesUntil([&] { return ed->fold_ranges.empty(); }));
  _At(ed, 0, 0);
  t.Key(SDLK_LEFTBRACKET, ctrl_shift);
  assert(ed->folded_lines.empty());
}
REGISTER_TEST(test_app_editing_fold_shortcuts);

// Tab over lines indents them (it used to replace them with the indentation);
// Shift+Tab takes it back off; one undo each.
void test_app_editing_tab_indents_selection()
{
  TestApp t({{"notes.txt", "a\nb\nc\n"}}, "notes.txt");
  Editor *ed = _Open(t);
  std::string unit = ed->doc_info.indent_style == DocIndentStyle::SPACES ? std::string(ed->doc_info.indent_size, ' ') : "\t";
  _Select(ed, 0, 0, 1, 1);
  t.Key(SDLK_TAB);
  assert(_TextIs(ed, unit + "a\n" + unit + "b\nc\n"));
  t.Key(SDLK_TAB);  // the same lines again
  assert(_TextIs(ed, unit + unit + "a\n" + unit + unit + "b\nc\n"));
  t.Key(SDLK_TAB, SDL_KMOD_SHIFT);
  t.Key(SDLK_TAB, SDL_KMOD_SHIFT);
  assert(_TextIs(ed, "a\nb\nc\n"));
  t.Key(SDLK_TAB, SDL_KMOD_SHIFT);  // nothing left to take off
  assert(_TextIs(ed, "a\nb\nc\n"));

  // Without a selection: Shift+Tab unindents the cursor's line, keeping it on its text.
  _At(ed, 2, 0);
  t.Key(SDLK_TAB);
  assert(_TextIs(ed, "a\nb\n" + unit + "c\n"));
  t.Key(SDLK_TAB, SDL_KMOD_SHIFT);
  assert(_TextIs(ed, "a\nb\nc\n"));
  assert(_CursorAt(ed, 2, 0));

  // Undo puts the lines back as they were.
  _Select(ed, 0, 0, 2, 1);
  t.Key(SDLK_TAB);
  assert(t.Command("editor.action.undo"));
  assert(_TextIs(ed, "a\nb\nc\n"));
}
REGISTER_TEST(test_app_editing_tab_indents_selection);

void test_app_editing_words_lines_and_paragraphs()
{
  TestApp t({{"notes.txt", "alpha beta gamma\nsecond line\n\nthird para\n"}}, "notes.txt");
  Editor *ed = _Open(t);
  _At(ed, 0, 0);
  t.Key(SDLK_RIGHT, SDL_KMOD_CTRL);
  int after_word = ed->cursor_a.column;
  assert(after_word >= 5 && after_word <= 6);
  t.Key(SDLK_LEFT, SDL_KMOD_CTRL);
  assert(_CursorAt(ed, 0, 0));
  t.Key(SDLK_DOWN, SDL_KMOD_CTRL);  // to the next paragraph boundary
  assert(ed->cursor_a.line >= 1);
  _At(ed, 0, 0);
  t.Key(SDLK_DOWN, SDL_KMOD_ALT);  // line 0 moves down
  assert(_TextIs(ed, "second line\nalpha beta gamma\n\nthird para\n"));
  t.Key(SDLK_UP, SDL_KMOD_ALT);
  assert(_TextIs(ed, "alpha beta gamma\nsecond line\n\nthird para\n"));
  _At(ed, 1, 0);
  t.Key(SDLK_END, SDL_KMOD_CTRL);
  assert(ed->cursor_a.line == 4);
  t.Key(SDLK_HOME, SDL_KMOD_CTRL);
  assert(_CursorAt(ed, 0, 0));
}
REGISTER_TEST(test_app_editing_words_lines_and_paragraphs);

void test_app_editing_clipboard()
{
  TestApp t({{"notes.txt", "copy me\nend\n"}}, "notes.txt");
  Editor *ed = _Open(t);
  _Select(ed, 0, 0, 0, 4);
  t.Key(SDLK_C, SDL_KMOD_CTRL);
  _At(ed, 1, 3);
  t.Key(SDLK_V, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "copy me\nendcopy\n"));
  _Select(ed, 0, 4, 0, 7);
  t.Key(SDLK_X, SDL_KMOD_CTRL);
  assert(_TextIs(ed, "copy\nendcopy\n"));
  _At(ed, 0, 0);
  t.Key(SDLK_V, SDL_KMOD_CTRL);
  assert(_TextIs(ed, " mecopy\nendcopy\n"));
  t.Key(SDLK_A, SDL_KMOD_CTRL);
  t.Type("all");
  assert(_TextIs(ed, "all"));
}
REGISTER_TEST(test_app_editing_clipboard);

// Several cursors: one per occurrence, typing at all of them, Escape back to one.
void test_app_editing_multiple_cursors()
{
  TestApp t({{"notes.txt", "foo bar foo\nfoo\n"}}, "notes.txt");
  Editor *ed = _Open(t);
  _Select(ed, 0, 0, 0, 3);
  t.Key(SDLK_L, (SDL_Keymod)(SDL_KMOD_CTRL | SDL_KMOD_SHIFT));  // every "foo"
  assert(ed->extra_cursors.size() == 2);
  t.Type("baz");
  assert(_TextIs(ed, "baz bar baz\nbaz\n"));
  t.Key(SDLK_ESCAPE);
  assert(ed->extra_cursors.empty());
  _Select(ed, 0, 0, 0, 3);
  t.Key(SDLK_D, SDL_KMOD_CTRL);  // the next "baz" too
  assert(ed->extra_cursors.size() == 1);
  t.Key(SDLK_ESCAPE);
  _At(ed, 0, 0);
  t.Key(SDLK_DOWN, (SDL_Keymod)(SDL_KMOD_CTRL | SDL_KMOD_ALT));  // a cursor below
  t.Key(SDLK_END);
  t.Type("!");
  std::string text = TestApp::Text(*ed);
  assert(text.find("baz!") != std::string::npos);
}
REGISTER_TEST(test_app_editing_multiple_cursors);

void test_app_editing_page_keys()
{
  std::string long_text;
  for (int i = 0; i < 300; i++) long_text += "line " + std::to_string(i) + "\n";
  TestApp t({{"notes.txt", long_text}}, "notes.txt");
  Editor *ed = _Open(t);
  _At(ed, 0, 0);
  t.Key(SDLK_PAGEDOWN);
  int page = ed->cursor_a.line;
  assert(page > 5);
  t.Key(SDLK_PAGEDOWN);
  assert(ed->cursor_a.line > page);
  t.Key(SDLK_PAGEUP);
  t.Key(SDLK_PAGEUP);
  assert(_CursorAt(ed, 0, 0));
  t.Frames(3);  // scrolled back up, drawn
}
REGISTER_TEST(test_app_editing_page_keys);

// The mouse: a click places the cursor, a double click selects a word, the wheel scrolls.
void test_app_editing_mouse()
{
  std::string long_text = "firstwordoflinezeroisaverylongonewithnospacesatallsoanyclickonithitsit\n";
  for (int i = 0; i < 200; i++) long_text += "line " + std::to_string(i) + "\n";
  TestApp t({{"notes.txt", long_text}}, "notes.txt");
  Editor *ed = _Open(t);
  t.Frames(2);
  SDL_FRect r = {ed->rect.x, ed->rect.y, ed->rect.w, ed->rect.h};
  assert(r.w > 0 && r.h > 0);
  // Into line 0's text (well past the gutter), from a cursor elsewhere. (The
  // text starts below the breadcrumb bar: measured where line 0 is drawn.)
  Rect line0 = ed->LineRect(t.Window().res.pack, 0);
  assert(line0.y >= r.y && line0.y < r.y + r.h / 2);
  float x = r.x + r.w / 3, y = line0.y + line0.h / 2;
  _At(ed, 5, 0);
  t.Click(x, y);
  assert(ed->cursor_a.line == 0 && ed->cursor_a.column > 0);
  t.Click(x, y, 2);  // the word
  std::string word = ed->buffer.GetRange({ed->cursor_b, ed->cursor_a});
  assert(word == "firstwordoflinezeroisaverylongonewithnospacesatallsoanyclickonithitsit");
  t.Click(x, y, 3);  // the line
  assert(ed->cursor_b.line == 0 && ed->cursor_b.column == 0 && ed->cursor_a.line == 1);

  // A click in the gutter's breakpoint column sets a breakpoint, another
  // clears it. (Its first few pixels are the sidebar edge, for resizing.)
  float gutter_x = r.x + BREAKPOINT_COLUMN_W - 4;
  assert(ed->breakpoints.empty());
  t.Click(gutter_x, y);
  assert(ed->breakpoints.size() == 1 && ed->breakpoints[0] == 1);
  t.Click(gutter_x, y);
  assert(ed->breakpoints.empty());

  F32 before = ed->target_scroll;
  SDL_Event wheel{};
  wheel.type = SDL_EVENT_MOUSE_WHEEL;
  wheel.wheel.windowID = t.WindowID();
  wheel.wheel.y = -5;
  wheel.wheel.mouse_x = x;
  wheel.wheel.mouse_y = r.y + r.h / 2;
  t.Send(wheel);
  t.Frames(3);
  assert(ed->target_scroll != before);
}
REGISTER_TEST(test_app_editing_mouse);

// A block of conflict markers pasted or typed into a file is a conflict at
// once: its hunks appear without a non-typing edit to refresh them (#436).
void test_app_editing_paste_conflict_markers()
{
  TestApp t({{"notes.txt", "top\nbottom\n"}}, "notes.txt");
  Editor *ed = _Open(t);
  assert(ed->Hunks().empty());
  _At(ed, 1, 0);
  assert(SDL_SetClipboardText("<<<<<<< HEAD\nours\n=======\ntheirs\n>>>>>>> branch\n") == true);
  ed->Paste();
  assert(ed->Hunks().size() == 1);
  assert(_TextIs(ed, "top\n<<<<<<< HEAD\nours\n=======\ntheirs\n>>>>>>> branch\nbottom\n"));
  _At(ed, 2, 0);  // inside "ours"
  assert(ed->ResolveHunkAtCursor(HunkChoice::CURRENT));
  assert(ed->Hunks().empty());
  assert(_TextIs(ed, "top\nours\nbottom\n"));
}
REGISTER_TEST(test_app_editing_paste_conflict_markers);

// The same block typed by hand: the hunk appears when its last line is in.
void test_app_editing_type_conflict_markers()
{
  TestApp t({{"notes.txt", "top\nbottom\n"}}, "notes.txt");
  Editor *ed = _Open(t);
  _At(ed, 1, 0);
  t.Type("<<<<<<< HEAD");
  t.Key(SDLK_RETURN);
  t.Type("ours");
  t.Key(SDLK_RETURN);
  t.Type("=======");
  t.Key(SDLK_RETURN);
  t.Type("theirs");
  t.Key(SDLK_RETURN);
  assert(ed->Hunks().empty());  // no end marker yet
  t.Type(">>>>>>> branch");
  assert(ed->Hunks().size() == 1);
}
REGISTER_TEST(test_app_editing_type_conflict_markers);

// Accepting an inline AI edit (Enter on its diff preview) is an edit like
// any other: the file is changed, and one undo puts the old code back.
void test_app_editing_accept_ai_edit_is_undoable()
{
  TestApp t({{"notes.txt", "keep\nold code\nkeep\n"}}, "notes.txt");
  Editor *editor = _Open(t);
  bool changed = false;
  auto on_changed = editor->on_document_changed;
  editor->on_document_changed = [&](const std::string &file) {
    changed = true;
    if (on_changed) on_changed(file);
  };
  RedactorWindow &w = t.Window();
  w.ai_edit.open = true;
  w.ai_edit.show_diff_preview = true;
  w.ai_edit.target_range = {{1, 0}, {1, 8}};
  w.ai_edit.original_code = "old code";
  w.ai_edit.proposed_code = "new\ncode";
  t.Key(SDLK_RETURN);
  assert(!w.ai_edit.open);
  assert(_TextIs(editor, "keep\nnew\ncode\nkeep\n"));
  assert(_CursorAt(editor, 1, 0));
  assert(editor->is_dirty && changed);

  assert(t.Command("editor.action.undo"));
  assert(_TextIs(editor, "keep\nold code\nkeep\n"));
}
REGISTER_TEST(test_app_editing_accept_ai_edit_is_undoable);

// Rejecting an inline AI edit (Escape on its diff preview) closes the preview
// and leaves the buffer, cursor and undo history untouched.
void test_app_editing_reject_ai_edit_leaves_buffer()
{
  TestApp t({{"notes.txt", "keep\nold code\nkeep\n"}}, "notes.txt");
  Editor *editor = _Open(t);
  bool changed = false;
  auto on_changed = editor->on_document_changed;
  editor->on_document_changed = [&](const std::string &file) {
    changed = true;
    if (on_changed) on_changed(file);
  };
  RedactorWindow &w = t.Window();
  w.ai_edit.open = true;
  w.ai_edit.show_diff_preview = true;
  w.ai_edit.target_range = {{1, 0}, {1, 8}};
  w.ai_edit.original_code = "old code";
  w.ai_edit.proposed_code = "new\ncode";
  t.Key(SDLK_ESCAPE);
  assert(!w.ai_edit.open);
  assert(_TextIs(editor, "keep\nold code\nkeep\n"));
  assert(!editor->is_dirty && !changed);
}
REGISTER_TEST(test_app_editing_reject_ai_edit_leaves_buffer);

// Multi-cursor paste with several cursors on one line, one clipboard line
// per cursor or the whole text at each: every cursor ends after its own paste.
void test_app_editing_multi_cursor_paste_positions()
{
  TestApp t({{"notes.txt", "a b c"}}, "notes.txt");
  Editor *ed = _Open(t);
  ed->cursor_a = ed->cursor_b = {0, 1};
  ed->extra_cursors = {{{0, 3}, {0, 3}}, {{0, 5}, {0, 5}}};
  assert(SDL_SetClipboardText("11\n22\n33") == true);
  ed->Paste();
  assert(_TextIs(ed, "a11 b22 c33"));
  auto all = ed->GetAllCursors();
  assert((all[0].active == BufferCurs{0, 3}));
  assert((all[1].active == BufferCurs{0, 7}));
  assert((all[2].active == BufferCurs{0, 11}));

  // Two lines for three cursors: the whole text at each.
  assert(t.Command("editor.action.undo"));
  assert(_TextIs(ed, "a b c"));
  ed->cursor_a = ed->cursor_b = {0, 1};
  ed->extra_cursors = {{{0, 3}, {0, 3}}, {{0, 5}, {0, 5}}};
  assert(SDL_SetClipboardText("p\nq") == true);
  ed->Paste();
  assert(_TextIs(ed, "ap\nq bp\nq cp\nq"));
  all = ed->GetAllCursors();
  assert((all[0].active == BufferCurs{1, 1}));
  assert((all[1].active == BufferCurs{2, 1}));
  assert((all[2].active == BufferCurs{3, 1}));
}
REGISTER_TEST(test_app_editing_multi_cursor_paste_positions);

namespace {

// A pointer move at window coordinates, left button held or not, then a frame.
void _MouseMove(TestApp &t, float x, float y, bool held)
{
  SDL_Event e{};
  e.type = SDL_EVENT_MOUSE_MOTION;
  e.motion.windowID = t.WindowID();
  e.motion.x = x;
  e.motion.y = y;
  e.motion.state = held ? SDL_BUTTON_LMASK : 0;
  t.Send(e);
  t.Frames(1);
}

void _LeftButton(TestApp &t, float x, float y, bool down)
{
  // What the pointer is over is worked out while drawing: arrive a frame before.
  if (down) _MouseMove(t, x, y, false);
  SDL_Event e{};
  e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
  e.button.windowID = t.WindowID();
  e.button.button = SDL_BUTTON_LEFT;
  e.button.down = down;
  e.button.clicks = 1;
  e.button.x = x;
  e.button.y = y;
  t.Send(e);
  t.Frames(1);
}

} // namespace

// Dragging with the left button selects from where it went down to where the
// pointer is, in either direction; releasing keeps the selection.
void test_app_editing_mouse_drag_selects()
{
  std::string text;
  for (int i = 0; i < 20; i++) text += "line " + std::to_string(i) + "\n";
  TestApp t({{"notes.txt", text}}, "notes.txt");
  Editor *ed = _Open(t);
  t.Frames(2);
  ResourcePack &pack = t.Window().res.pack;
  // Far right of a line: its end.
  float x = ed->rect.x + ed->rect.w * 0.8f;
  auto row_y = [&](int line) {
    Rect r = ed->LineRect(pack, line);
    return r.y + r.h / 2;
  };

  _LeftButton(t, x, row_y(2), true);
  assert(_CursorAt(ed, 2, 6));
  _MouseMove(t, x, row_y(4), true);
  assert(_CursorAt(ed, 4, 6));
  assert(ed->cursor_b.line == 2 && ed->cursor_b.column == 6);
  assert(ed->buffer.GetRange({ed->cursor_b, ed->cursor_a}) == "\nline 3\nline 4");
  // Back up past the start: the selection turns around.
  _MouseMove(t, x, row_y(1), true);
  assert(_CursorAt(ed, 1, 6));
  assert(ed->cursor_b.line == 2 && ed->cursor_b.column == 6);
  _LeftButton(t, x, row_y(1), false);
  assert(ed->buffer.GetRange({ed->cursor_a, ed->cursor_b}) == "\nline 2");
  // After the release, moving the pointer changes nothing.
  _MouseMove(t, x, row_y(8), false);
  assert(_CursorAt(ed, 1, 6));
  // Typing replaces what was dragged over.
  t.Type("X");
  assert(_TextIs(ed, "line 0\nline 1X\nline 3\nline 4\nline 5\nline 6\nline 7\nline 8\nline 9\n"
                     "line 10\nline 11\nline 12\nline 13\nline 14\nline 15\nline 16\nline 17\nline 18\nline 19\n"));
}
REGISTER_TEST(test_app_editing_mouse_drag_selects);

// Dragging below the editor scrolls the text and carries the selection on to
// lines that were out of sight.
void test_app_editing_mouse_drag_below_scrolls()
{
  std::string text;
  for (int i = 0; i < 300; i++) text += "line " + std::to_string(i) + "\n";
  TestApp t({{"notes.txt", text}}, "notes.txt");
  Editor *ed = _Open(t);
  t.Frames(2);
  ResourcePack &pack = t.Window().res.pack;
  float x = ed->rect.x + ed->rect.w * 0.8f;
  Rect first = ed->LineRect(pack, 0);
  float start_y = first.y + first.h / 2;
  _At(ed, 0, 0);
  F32 scroll_before = ed->target_scroll;

  _LeftButton(t, x, start_y, true);
  assert(ed->cursor_b.line == 0);
  float below = ed->rect.y + ed->rect.h + 40;
  int last_line = 0;
  for (int i = 0; i < 30; i++) {
    _MouseMove(t, x, below, true);
    last_line = ed->cursor_a.line;
  }
  t.Frames(10);  // the scroll animation catches up
  assert(ed->target_scroll > scroll_before);
  assert(last_line > 15);
  assert(ed->cursor_b.line == 0 && ed->cursor_b.column == 6);
  _LeftButton(t, x, below, false);
  std::string selected = ed->buffer.GetRange({ed->cursor_b, ed->cursor_a});
  assert(selected.starts_with("\nline 1\nline 2\n"));
  assert(std::count(selected.begin(), selected.end(), '\n') == ed->cursor_a.line);
}
REGISTER_TEST(test_app_editing_mouse_drag_below_scrolls);
