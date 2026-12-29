#include "test_app.hpp"
#include <algorithm>
#include <set>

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

// With the find box focused, the editor's rename (F2) does not start and F9
// (a breakpoint) does not reach the editor behind the box. Both are gated on
// no text field having the keys.
void test_app_editor_commands_function_keys_with_find_focused()
{
  TestApp t({{"a.txt", "hello world\nsecond line\n"}}, "a.txt");
  _OpenText(t);
  RedactorWindow &w = t.Window();

  assert(t.Command("editor.action.find"));
  assert(w.search.show && w.search.buf.focused);
  t.Key(SDLK_F2);
  t.Frames(2);
  assert(!w.lsp_rename.open);
  assert(w.search.buf.focused);

  Editor *ed = t.ActiveEditor();
  t.Key(SDLK_F9);
  t.Frames(2);
  assert(w.search.buf.focused);
  assert(!t.app->dap.HasBreakpoint(ed->file_target.filename, 1));

  // Back to the editor (Find again closes the box): F9 sets the breakpoint.
  assert(t.Command("editor.action.find"));
  assert(!w.search.show && ed->is_focused);
  t.Key(SDLK_F9);
  t.Frames(2);
  assert(t.app->dap.HasBreakpoint(ed->file_target.filename, 1));
}
REGISTER_TEST(test_app_editor_commands_function_keys_with_find_focused);

// The merge keys move through and resolve conflict hunks in the editor; with
// the find box focused they must not touch the editor behind it (F7 had no
// gate, like F9 had).
void test_app_editor_commands_merge_keys_with_find_focused()
{
  const std::string text = "top\n<<<<<<< HEAD\nours\n=======\ntheirs\n>>>>>>> branch\nmid\n"
                           "<<<<<<< HEAD\na\n=======\nb\n>>>>>>> branch\n";
  TestApp t({{"a.txt", text}}, "a.txt");
  Editor *ed = _OpenText(t, text);
  RedactorWindow &w = t.Window();
  assert(ed->Hunks().size() == 2);
  ed->cursor_a = ed->cursor_b = {0, 0};

  assert(t.Command("editor.action.find"));
  assert(w.search.show && w.search.buf.focused);
  t.Key(SDLK_F7);
  t.Key(SDLK_F7, SDL_KMOD_SHIFT);
  t.Key(SDLK_1, SDL_KMOD_CTRL | SDL_KMOD_ALT);
  t.Key(SDLK_2, SDL_KMOD_CTRL | SDL_KMOD_ALT);
  t.Key(SDLK_3, SDL_KMOD_CTRL | SDL_KMOD_ALT);
  t.Frames(2);
  assert(w.search.buf.focused);
  assert(ed->cursor_a.line == 0 && ed->cursor_a.column == 0);
  assert(ed->Hunks().size() == 2);
  assert(TestApp::Text(*ed) == text);

  // Back to the editor (Find again closes the box): F7 jumps to the first hunk.
  assert(t.Command("editor.action.find"));
  assert(!w.search.show && ed->is_focused);
  t.Key(SDLK_F7);
  t.Frames(2);
  assert(ed->cursor_a.line == 1);
  t.Key(SDLK_1, SDL_KMOD_CTRL | SDL_KMOD_ALT);
  t.Frames(2);
  assert(ed->Hunks().size() == 1);
}
REGISTER_TEST(test_app_editor_commands_merge_keys_with_find_focused);

// Every shortcut gated on no text field having the keys, pressed with the find
// box and then the debugger's REPL line focused: the editor behind keeps its
// text, cursor, selection, breakpoints and history, and the field keeps the
// keyboard. The REPL comes after the shortcuts in the event order, so a key
// the find box doesn't use itself (Ctrl+/, Alt+Left there) is the test.
void test_app_editor_commands_gated_keys_with_field_focused()
{
  const std::string text = "hello world\n<<<<<<< HEAD\nours\n=======\ntheirs\n>>>>>>> branch\n";
  TestApp t({{"a.txt", text}}, "a.txt");
  Editor *ed = _OpenText(t, text);
  RedactorWindow &w = t.Window();
  assert(ed->Hunks().size() == 1);
  // The bundled plugins' shortcuts are in the table too: they must be loaded.
  // Most bundled plugins start off, so turn these on.
  for (const char *name : {"comment-toggle-lua", "case-transform-lua", "sqlite"}) {
    assert(t.app->ext_host.SetPluginEnabled(name, true));
  }
  for (const char *id : {"commentToggle.toggle", "caseTransform.upper", "caseTransform.lower", "sqlite.runQuery"}) {
    assert(t.app->commands.Get(id) != nullptr);
  }

  struct Row
  {
    const char *command;
    SDL_Keycode key;
    SDL_Keymod mod;
  };
  const Row rows[] = {
    {"debug.toggleBreakpoint", SDLK_F9, SDL_KMOD_NONE},
    {"merge.nextConflict", SDLK_F7, SDL_KMOD_NONE},
    {"merge.previousConflict", SDLK_F7, SDL_KMOD_SHIFT},
    {"merge.acceptCurrent", SDLK_1, SDL_KMOD_CTRL | SDL_KMOD_ALT},
    {"merge.acceptIncoming", SDLK_2, SDL_KMOD_CTRL | SDL_KMOD_ALT},
    {"merge.acceptBoth", SDLK_3, SDL_KMOD_CTRL | SDL_KMOD_ALT},
    {"navigateBack", SDLK_LEFT, SDL_KMOD_ALT},
    {"navigateForward", SDLK_RIGHT, SDL_KMOD_ALT},
    {"sqlite.executeQuery / sqlite.runQuery", SDLK_RETURN, SDL_KMOD_CTRL},
    {"commentToggle.toggle", SDLK_SLASH, SDL_KMOD_CTRL},
    {"caseTransform.upper", SDLK_U, SDL_KMOD_CTRL | SDL_KMOD_SHIFT},
    {"caseTransform.lower", SDLK_L, SDL_KMOD_CTRL | SDL_KMOD_ALT},
  };
  const RedactorWindow::NavLocation there = {ed->file_target.filename, {3, 0}};
  const BufferCurs sel_a = {0, 5}, sel_b = {0, 0}; // "hello" selected

  for (bool repl : {false, true}) {
    for (const Row &row : rows) {
      ed->cursor_a = sel_a;
      ed->cursor_b = sel_b;
      w.nav_back_stack = {there};
      w.nav_forward_stack = {there};
      if (repl) {
        if (w.search.show) assert(t.Command("editor.action.find")); // closes it
        w.dap_repl_input.focused = true;
        w.dap_repl_input.buf = "1+1";
        w.dap_repl_input.cursor = 3;
      } else if (!w.search.show) {
        assert(t.Command("editor.action.find"));
      }
      assert(w.TextFieldHasKeys());
      size_t console = t.app->dap.console_output.size();

      t.Key(row.key, row.mod);
      t.Frames(2);
      printf("  %s with the %s focused\n", row.command, repl ? "REPL" : "find box");
      assert(TestApp::Text(*ed) == text);
      assert(ed->Hunks().size() == 1);
      assert(ed->cursor_a == sel_a && ed->cursor_b == sel_b);
      assert(w.nav_back_stack.size() == 1 && w.nav_forward_stack.size() == 1);
      assert(!t.app->dap.HasBreakpoint(ed->file_target.filename, 1));
      if (repl) {
        assert(w.dap_repl_input.focused);
        // Ctrl+Enter is the REPL's Enter: it sends the line to the console.
        if (row.key == SDLK_RETURN) assert(t.app->dap.console_output.size() == console + 2);
        // Alt+Left moves the REPL line's cursor instead of going back.
        if (row.key == SDLK_LEFT) assert(w.dap_repl_input.cursor == 2);
      } else {
        assert(w.search.show && w.search.buf.focused);
      }
    }
  }

  w.dap_repl_input.focused = false;
  w.dap_repl_input.buf.clear();

  // The terminal: only Ctrl+Shift and Cmd shortcuts start there, so of these
  // only a plugin's Ctrl+Shift+U could reach the editor.
  if (std::filesystem::exists("/bin/sh")) {
    t.app->config.terminal_cmd = {"/bin/sh"};
    assert(t.Command("workbench.action.newTerminal"));
    w.layout.show_term = true;
    w.FocusTerminal(w.GetActiveTerminal());
    t.Frames(3);
    assert(w.TerminalHasKeys());
    ed->cursor_a = sel_a;
    ed->cursor_b = sel_b;
    t.Key(SDLK_U, SDL_KMOD_CTRL | SDL_KMOD_SHIFT);
    t.Frames(2);
    assert(TestApp::Text(*ed) == text);
    w.layout.show_term = false;
  }

  // With the editor focused the same keys do reach it.
  ed->is_focused = true;
  assert(!w.TextFieldHasKeys());
  ed->cursor_a = ed->cursor_b = {0, 0};
  w.nav_back_stack = {there};
  t.Key(SDLK_LEFT, SDL_KMOD_ALT);
  t.Frames(2);
  assert(ed->cursor_a.line == 3);
  ed->cursor_a = ed->cursor_b = {0, 0};
  t.Key(SDLK_SLASH, SDL_KMOD_CTRL);
  t.Frames(2);
  assert(TestApp::Text(*ed).starts_with("// hello world\n"));
}
REGISTER_TEST(test_app_editor_commands_gated_keys_with_field_focused);

// The input layers' order is the event order: modal inputs and popups, then the
// shortcuts, then the text fields, then the leftover keys. A key a focused
// field doesn't use is taken last, so neither the editor's own key handling
// (Ctrl+L, select line) nor its typing sees it.
void test_app_input_layers_order_and_leftover_keys()
{
  std::vector<std::string> names;
  for (const RedactorWindow::InputLayer &layer : RedactorWindow::InputLayers()) names.push_back(layer.name);
  auto at = [&](const char *name) {
    auto it = std::find(names.begin(), names.end(), name);
    assert(it != names.end());
    return it - names.begin();
  };
  assert(at("ai-edit-modal") < at("ai-edit-prompt"));
  assert(at("ai-edit-prompt") < at("popup"));
  assert(at("popup") < at("action-menu"));
  assert(at("color-picker") < at("find"));
  assert(at("lsp-code-actions") < at("agent-picker"));
  assert(at("agent-picker") < at("shortcuts"));
  assert(at("shortcuts") < at("dap-repl"));
  assert(at("dap-repl") < at("agent-prompt"));
  assert(at("search-query") < at("search-path"));
  assert(at("search-replace") < at("plugin-modal"));
  assert(at("roadmap-inputs") < at("field-leftover-keys"));
  assert(at("field-leftover-keys") == (long)names.size() - 1);
  assert(std::set<std::string>(names.begin(), names.end()).size() == names.size());

  const std::string text = "hello world\nsecond line\n";
  TestApp t({{"a.txt", text}}, "a.txt");
  Editor *ed = _OpenText(t, text);
  RedactorWindow &w = t.Window();
  const BufferCurs sel_a = {0, 5}, sel_b = {0, 0};
  ed->cursor_a = sel_a;
  ed->cursor_b = sel_b;

  // With the find box focused: Ctrl+L and typed text that it does not take.
  assert(t.Command("editor.action.find"));
  assert(w.TextFieldHasKeys());
  t.Key(SDLK_L, SDL_KMOD_CTRL);
  t.Frames(2);
  assert(ed->cursor_a == sel_a && ed->cursor_b == sel_b);
  assert(TestApp::Text(*ed) == text);

  // Key-up and mouse events are not leftover keys.
  SDL_Event up = {};
  up.type = SDL_EVENT_KEY_UP;
  assert(w.HandleFieldLeftoverKeys(up));
  SDL_Event motion = {};
  motion.type = SDL_EVENT_MOUSE_MOTION;
  assert(!w.HandleFieldLeftoverKeys(motion));

  // With the editor focused, Ctrl+L selects the line again.
  assert(t.Command("editor.action.find")); // closes the box
  ed->is_focused = true;
  assert(!w.TextFieldHasKeys());
  assert(!w.HandleFieldLeftoverKeys(up));
  t.Key(SDLK_L, SDL_KMOD_CTRL);
  t.Frames(2);
  assert(ed->cursor_a != sel_a || ed->cursor_b != sel_b);
}
REGISTER_TEST(test_app_input_layers_order_and_leftover_keys);

// A chord that only starts a sequence (emacs's Ctrl+X) is a focused text
// field's own key: Ctrl+X cuts in the REPL line instead of waiting for a second
// key. With the editor focused it still starts the sequence.
void test_app_sequence_prefix_reaches_focused_field()
{
  const std::string text = "hello world\nsecond line\n";
  TestApp t({{"a.txt", text}}, "a.txt");
  Editor *ed = _OpenText(t, text);
  RedactorWindow &w = t.Window();
  t.app->config.keybindings["workbench.action.saveFile"] = "Ctrl+X Ctrl+S";
  assert(w.Keys().pending.empty());

  w.dap_repl_input.focused = true;
  w.dap_repl_input.buf = "abc";
  w.dap_repl_input.sel_start = 0;
  w.dap_repl_input.cursor = 3;
  assert(w.TextFieldHasKeys());
  SDL_SetModState(SDL_KMOD_CTRL); // TextInput reads the modifiers from SDL itself
  t.Key(SDLK_X, SDL_KMOD_CTRL);
  SDL_SetModState(SDL_KMOD_NONE);
  t.Frames(2);
  assert(w.dap_repl_input.buf.empty());
  assert(w.Keys().pending.empty());
  assert(TestApp::Text(*ed) == text);

  // Editor focused: the prefix waits for its second key.
  w.dap_repl_input.focused = false;
  ed->is_focused = true;
  assert(!w.TextFieldHasKeys());
  t.Key(SDLK_X, SDL_KMOD_CTRL);
  t.Frames(2);
  assert(w.Keys().pending.size() == 1);
}
REGISTER_TEST(test_app_sequence_prefix_reaches_focused_field);

#if REDACTOR_QUICKJS
// The find bar's whole-word and regex toggles narrow the matches, an invalid
// pattern says so, and Replace All uses the groups of a regex match (#460).
void test_app_editor_commands_find_regex_and_whole_word()
{
  TestApp t({{"a.txt", "foo Foo food\nname=value other=thing\n"}}, "a.txt");
  _OpenText(t, "foo Foo food\nname=value other=thing\n");
  RedactorWindow &w = t.Window();

  w.search.buf.buf = "foo";
  w.UpdateSearchMatches();
  assert(w.search.matches.size() == 3);  // foo, Foo, and the one inside food
  w.search.whole_word = true;
  w.UpdateSearchMatches();
  assert(w.search.matches.size() == 2);
  w.search.match_case = true;
  w.UpdateSearchMatches();
  assert(w.search.matches.size() == 1);
  w.search.whole_word = w.search.match_case = false;

  w.search.use_regex = true;
  w.search.buf.buf = "fo+d?";
  w.UpdateSearchMatches();
  assert(w.search.matches.size() == 3 && w.search.error.empty());

  w.search.buf.buf = "(";
  w.UpdateSearchMatches();
  assert(w.search.matches.empty() && !w.search.error.empty());
  w.search.buf.buf = "foo";
  w.UpdateSearchMatches();
  assert(w.search.error.empty());

  // Replace All with groups swaps each name=value into value=name.
  w.search.buf.buf = "(\\w+)=(\\w+)";
  w.search.replace_buf.buf = "$2=$1";
  w.UpdateSearchMatches();
  assert(w.search.matches.size() == 2);
  w.ReplaceAllMatches();
  assert(TestApp::Text(*t.Window().GetEditor()) == "foo Foo food\nvalue=name thing=other\n");
  assert(t.Command("editor.action.undo"));
  assert(TestApp::Text(*t.Window().GetEditor()) == "foo Foo food\nname=value other=thing\n");

  // Replace (one) too, and a plain search takes $1 literally.
  w.search.buf.buf = "(\\w+)=(\\w+)";
  w.UpdateSearchMatches();
  w.ReplaceCurrentMatch();
  assert(TestApp::Text(*t.Window().GetEditor()) == "foo Foo food\nvalue=name other=thing\n");
  w.search.use_regex = false;
  w.search.buf.buf = "other";
  w.search.replace_buf.buf = "$1";
  w.UpdateSearchMatches();
  w.ReplaceAllMatches();
  assert(TestApp::Text(*t.Window().GetEditor()) == "foo Foo food\nvalue=name $1=thing\n");
}
REGISTER_TEST(test_app_editor_commands_find_regex_and_whole_word);

// A regex match can run over line breaks: it is found, selected whole and
// replaced, as one undo step.
void test_app_editor_commands_find_regex_across_lines()
{
  const std::string text = "foo\nbar\nfoo\nbaz\nfoo\nbar\n";
  TestApp t({{"a.txt", text}}, "a.txt");
  _OpenText(t, text);
  RedactorWindow &w = t.Window();

  w.search.use_regex = true;
  w.search.buf.buf = "foo\\nba(.)";
  w.UpdateSearchMatches();
  assert(w.search.matches.size() == 3);
  assert(w.search.matches[0].from.line == 0 && w.search.matches[0].from.column == 0);
  assert(w.search.matches[0].to.line == 1 && w.search.matches[0].to.column == 3);
  assert(w.search.matches[1].from.line == 2 && w.search.matches[1].to.line == 3);
  // The match is what is selected.
  Editor *ed = t.Window().GetEditor();
  assert(ed->cursor_b.line == 0 && ed->cursor_a.line == 1 && ed->cursor_a.column == 3);

  w.search.replace_buf.buf = "[$1]";
  w.ReplaceAllMatches();
  assert(TestApp::Text(*ed) == "[r]\n[z]\n[r]\n");
  assert(t.Command("editor.action.undo"));
  assert(TestApp::Text(*ed) == text);

  // A pattern that never finishes is cut off, and says so.
  w.search.buf.buf = "(a+)+$";
  ed->ReplaceLines(0, (I32)ed->buffer.lines.size(), "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!\n");
  w.UpdateSearchMatches();
  assert(w.search.timed_out && w.search.matches.empty());
  ed->ReplaceLines(0, (I32)ed->buffer.lines.size(), text);

  // ^ and $ work per line.
  w.search.buf.buf = "^ba";
  w.UpdateSearchMatches();
  assert(w.search.matches.size() == 3);
  w.search.buf.buf = "o$";
  w.UpdateSearchMatches();
  assert(w.search.matches.size() == 3);
}
REGISTER_TEST(test_app_editor_commands_find_regex_across_lines);
#endif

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

  ed->ghost.text = " foo bar";
  assert(t.Command("editor.action.acceptGhostWord"));
  assert(TestApp::Text(*ed) == "x foo\n");
  assert(ed->ghost.text == " bar");
  assert(t.Command("editor.action.acceptGhostText") );
  assert(TestApp::Text(*ed) == "x foo bar\n");
  assert(ed->ghost.text.empty());

  // Trigger asks for a suggestion: pending, with the debounce already past.
  // Checked before any frame runs: a frame sends the request once the app has
  // been up longer than the debounce, and with no LLM running in tests that
  // clears `pending` and leaves no request id to look at.
  assert(t.Command("llm.triggerCompletion", 0));
  assert(ed->ghost.pending);
  assert(ed->last_edit_time == 0);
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

// Replace after the text changed under the find bar's matches (an edit, an
// undo, a reload) works on fresh matches: it never writes at a stale position.
void test_app_editor_commands_replace_after_edit_uses_fresh_matches()
{
  TestApp t({{"a.txt", "foo a\nfoo b\nfoo c\n"}}, "a.txt");
  Editor *ed = _OpenText(t, "foo a\nfoo b\nfoo c\n");
  RedactorWindow &w = t.Window();
  w.ShowFind(true);
  w.search.buf.buf = "foo";
  w.search.replace_buf.buf = "X";
  w.UpdateSearchMatches();
  assert(w.search.matches.size() == 3);
  w.search.match_index = 2;

  // Delete the first line: the third match now points past the end.
  ed->cursor_b = {0, 0};
  ed->cursor_a = {1, 0};
  ed->Remove();
  assert(TestApp::Text(*ed) == "foo b\nfoo c\n");

  w.ReplaceCurrentMatch();
  std::string text = TestApp::Text(*ed);
  assert(text == "X b\nfoo c\n" || text == "foo b\nX c\n");

  // Replace all after another edit: only real matches are touched.
  ed->cursor_b = ed->cursor_a = {0, 0};
  ed->Insert("foo foo ");
  w.ReplaceAllMatches();
  assert(TestApp::Text(*ed).find("foo") == std::string::npos);
}
REGISTER_TEST(test_app_editor_commands_replace_after_edit_uses_fresh_matches);

// Replace acts on the match alone, even with extra cursors in the editor.
void test_app_editor_commands_replace_ignores_extra_cursors()
{
  TestApp t({{"a.txt", "foo bar\nbaz qux\n"}}, "a.txt");
  Editor *ed = _OpenText(t, "foo bar\nbaz qux\n");
  RedactorWindow &w = t.Window();
  w.ShowFind(true);
  w.search.buf.buf = "foo";
  w.search.replace_buf.buf = "X";
  w.UpdateSearchMatches();
  assert(w.search.matches.size() == 1);

  ed->extra_cursors.push_back({{1, 4}, {1, 4}});
  w.ReplaceCurrentMatch();
  assert(TestApp::Text(*ed) == "X bar\nbaz qux\n");

  w.search.buf.buf = "ba";
  w.search.replace_buf.buf = "Y";
  w.UpdateSearchMatches();
  assert(w.search.matches.size() == 2);
  ed->extra_cursors.push_back({{0, 0}, {0, 0}});
  w.ReplaceAllMatches();
  assert(TestApp::Text(*ed) == "X Yr\nYz qux\n");
}
REGISTER_TEST(test_app_editor_commands_replace_ignores_extra_cursors);

// Replace edge cases: a replacement holding the search text, a zero-width
// regex, case folding past ASCII, and Replace All as one undo step.
static Editor *_FindReady(TestApp &t, const std::string &text, const char *find, const char *replace)
{
  Editor *ed = _OpenText(t, text);
  RedactorWindow &w = t.Window();
  w.ShowFind(true);
  w.search.buf.buf = find;
  w.search.replace_buf.buf = replace;
  w.UpdateSearchMatches();
  return ed;
}

void test_app_replace_all_with_text_containing_the_match()
{
  TestApp t({{"a.txt", "a b a\n"}}, "a.txt");
  Editor *ed = _FindReady(t, "a b a\n", "a", "aa");
  t.Window().ReplaceAllMatches();
  assert(TestApp::Text(*ed) == "aa b aa\n");
  t.Window().ReplaceAllMatches();   // again: each a once more, no runaway
  assert(TestApp::Text(*ed) == "aaaa b aaaa\n");
}
REGISTER_TEST(test_app_replace_all_with_text_containing_the_match);

// Replace one: the next match is after what was put in, not inside it.
void test_app_replace_current_moves_past_the_replacement()
{
  TestApp t({{"a.txt", "a a\n"}}, "a.txt");
  Editor *ed = _FindReady(t, "a a\n", "a", "aa");
  RedactorWindow &w = t.Window();
  w.search.match_index = 0;
  w.ReplaceCurrentMatch();
  w.ReplaceCurrentMatch();
  assert(TestApp::Text(*ed) == "aa aa\n");
}
REGISTER_TEST(test_app_replace_current_moves_past_the_replacement);

static void _ZeroWidthFind(RedactorWindow &w, const char *pattern, const char *replacement)
{
  w.ShowFind(true);
  w.search.use_regex = true;
  w.search.buf.buf = pattern;
  w.search.replace_buf.buf = replacement;
  w.UpdateSearchMatches();
}

// ^ matches at every line start: found as carets, and Replace All inserts there.
void test_app_replace_all_zero_width_regex()
{
  TestApp t({{"a.txt", "one\ntwo\n"}}, "a.txt");
  Editor *ed = _OpenText(t, "one\ntwo\n");
  RedactorWindow &w = t.Window();
  _ZeroWidthFind(w, "^", "> ");
  assert(w.search.matches.size() == 3);  // the empty last line too
  assert(w.search.matches[1].from.line == 1 && w.search.matches[1].from == w.search.matches[1].to);
  w.ReplaceAllMatches();
  assert(TestApp::Text(*ed) == "> one\n> two\n> ");
}
REGISTER_TEST(test_app_replace_all_zero_width_regex);

void test_app_replace_all_zero_width_end_of_line()
{
  TestApp t({{"a.txt", "one\ntwo"}}, "a.txt");
  Editor *ed = _OpenText(t, "one\ntwo");
  RedactorWindow &w = t.Window();
  _ZeroWidthFind(w, "$", ";");
  assert(w.search.matches.size() == 2);
  w.ReplaceAllMatches();
  assert(TestApp::Text(*ed) == "one;\ntwo;");
}
REGISTER_TEST(test_app_replace_all_zero_width_end_of_line);

// Replace one with an empty match moves on to the next line, not the same spot.
void test_app_replace_current_zero_width_moves_on()
{
  TestApp t({{"a.txt", "a\nb\n"}}, "a.txt");
  Editor *ed = _OpenText(t, "a\nb\n");
  RedactorWindow &w = t.Window();
  _ZeroWidthFind(w, "$", "!");
  w.search.match_index = 0;
  w.ReplaceCurrentMatch();
  w.ReplaceCurrentMatch();
  w.ReplaceCurrentMatch();
  assert(TestApp::Text(*ed) == "a!\nb!\n!");
  w.ReplaceCurrentMatch();  // nothing past the last one: wraps, still terminates
}
REGISTER_TEST(test_app_replace_current_zero_width_moves_on);

void test_app_find_ignores_case_past_ascii()
{
  TestApp t({{"a.txt", "\xC4\x8C" "esko \xC4\x8D" "esko\n"}}, "a.txt");   // Česko česko
  _FindReady(t, "\xC4\x8C" "esko \xC4\x8D" "esko\n", "\xC4\x8D" "esko", "x");
  assert(t.Window().search.matches.size() == 2);
}
REGISTER_TEST(test_app_find_ignores_case_past_ascii);

void test_app_replace_all_is_one_undo_step()
{
  TestApp t({{"a.txt", "x y x y x\n"}}, "a.txt");
  Editor *ed = _FindReady(t, "x y x y x\n", "x", "z");
  t.Window().ReplaceAllMatches();
  assert(TestApp::Text(*ed) == "z y z y z\n");
  assert(t.Command("editor.action.undo"));
  assert(TestApp::Text(*ed) == "x y x y x\n");
}
REGISTER_TEST(test_app_replace_all_is_one_undo_step);

// The diagnostics quick-pick lists every diagnostic across open files, errors
// first, and jumps to the chosen one (opening its file if needed).
void test_app_diagnostics_quick_pick()
{
  TestApp t({{"a.txt", "a0\na1\na2\na3\na4\n"}, {"b.txt", "b0\nb1\nb2\nb3\nb4\n"}}, "a.txt");
  _OpenText(t, "a0\na1\na2\na3\na4\n");
  OpenFile(t.Window(), (t.workspace / "b.txt").string());
  RedactorWindow &w = t.Window();
  assert(t.FramesUntil([&] { Editor *e = w.GetEditor(); return e && e->IsFile((t.workspace / "b.txt").string()); }));

  // Find both editors and give each a diagnostic (b warning, a error).
  Editor *ea = nullptr, *eb = nullptr;
  for (auto &box : t.app->editor_controller.editors) {
    Editor *e = box.get();
    if (!e || !e->file_target.is_file) continue;
    if (e->file_target.filename.find("a.txt") != std::string::npos) ea = e;
    if (e->file_target.filename.find("b.txt") != std::string::npos) eb = e;
  }
  assert(ea && eb);
  LspDiagnostic err; err.line_start = 3; err.col_start = 1; err.severity = 1; err.msg = "the error";
  LspDiagnostic warn; warn.line_start = 1; warn.col_start = 0; warn.severity = 2; warn.msg = "the warning";
  ea->SetPluginDiagnostics({err});
  eb->SetPluginDiagnostics({warn});

  // Open the quick-pick: both diagnostics are listed, the error sorts first.
  assert(t.Command("workbench.actions.view.problems"));
  assert(w.plugin_quick_pick.open);
  assert(w.plugin_quick_pick.items.size() == 2);
  assert(w.plugin_quick_pick.items[0].label.rfind("[E]", 0) == 0);
  assert(w.plugin_quick_pick.items[1].label.rfind("[W]", 0) == 0);
  assert(w.plugin_quick_pick.items[0].description.find("a.txt:4") != std::string::npos);  // 1-based line

  // Pick the error (row 0): it jumps to a.txt line 3, and the picker closes.
  w.plugin_quick_pick.selected = 0;
  w.plugin_quick_pick.execute = true;
  t.Frames(2);
  assert(!w.plugin_quick_pick.open);
  Editor *active = t.ActiveEditor();
  assert(active && active->file_target.filename.find("a.txt") != std::string::npos);
  assert(active->cursor_a.line == 3 && active->cursor_a.column == 1);
}
REGISTER_TEST(test_app_diagnostics_quick_pick);

// With nothing wrong, the quick-pick still opens but lists nothing.
void test_app_diagnostics_quick_pick_empty()
{
  TestApp t({{"a.txt", "clean\n"}}, "a.txt");
  _OpenText(t, "clean\n");
  RedactorWindow &w = t.Window();
  assert(t.Command("workbench.actions.view.problems"));
  assert(w.plugin_quick_pick.open);
  assert(w.plugin_quick_pick.items.empty());
}
REGISTER_TEST(test_app_diagnostics_quick_pick_empty);
