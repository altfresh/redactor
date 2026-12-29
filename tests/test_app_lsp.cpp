// Language server features on a real window (test_app.hpp), against the
// offline fake server in fake_lsp_server.py, set up for ".fake" files.
#include "test_app.hpp"
#include "Basics/Paths.hpp"

#include <algorithm>
#include <cstdlib>

namespace {

namespace fs = std::filesystem;

const char *kSource =
  "fn add(a, b)\n"
  "let total = 42\n"
  "add(total, 1)\n"
  "TODO: tidy up\n"
  "fn main()\n";

// Points the user config at the fake server for .fake files. Before the app
// starts: it reads its language servers then.
void _UseFakeServer(const std::string &extra_args = "")
{
  if (std::system("python3 --version > /dev/null 2>&1") != 0) TestSkip("no python3 for the fake language server");
  fs::path script = fs::path(__FILE__).parent_path() / "fake_lsp_server.py";
  fs::path config = Paths::UserConfigFile();
  fs::create_directories(config.parent_path());
  std::ofstream(config) << "[lsp.fake]\n"
                        << "command = [\"python3\", \"-I\", \"" << script.string() << "\"" << extra_args << "]\n"
                        << "extensions = [\".fake\"]\n"
                        << "language_id = \"fake\"\n";
}

// Opens main.fake and waits until its server has answered (its diagnostic is in).
Editor *_Open(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *editor = t.ActiveEditor();
  editor->is_focused = true;
  bool diagnosed = t.FramesUntil([&] {
    const std::vector<LspDiagnostic> *diags = editor->GetDiagnostics();
    return diags && !diags->empty();
  }, 3000);
  assert(diagnosed);
  return editor;
}

void _At(Editor *editor, int line, int column)
{
  editor->cursor_a = {line, column};
  editor->cursor_b = editor->cursor_a;
}

} // namespace

// Render-on-demand relies on LspService::Update() reporting when it applied an
// async change (a published diagnostic), so the loop repaints even after the
// editor has gone idle. This checks that signal end to end against the fake
// server: it reports work when the diagnostic lands, and idles once drained.
void test_app_lsp_update_signals_work()
{
  _UseFakeServer();
  TestApp t({{"main.fake", kSource}}, "main.fake", {"--render-on-demand"});
  Editor *editor = _Open(t);  // first diagnostic delivered and drained
  assert(editor->GetDiagnostics()->size() == 1);

  // Trigger a fresh diagnostic with an edit (one frame sends didChange), then
  // drain directly — not via Iterate — so we can read the return value as the
  // asynchronous diagnostic lands. A reply can't arrive within that single
  // frame (it is a server round trip), so the direct loop is what catches it.
  _At(editor, 0, 0);
  t.Type("TODO ");
  bool saw_work = false;
  for (int i = 0; i < 600 && !saw_work; i++) {
    if (t.app->lsp_service->Update()) saw_work = true;
    else SDL_Delay(5);
  }
  assert(saw_work);  // Update() reported work — this is what wakes the renderer
  assert(editor->GetDiagnostics()->size() == 2);

  // Once fully drained it returns to idle — no spurious wakes while nothing
  // changes (so an idle e-ink panel can stay quiet with a server attached).
  bool idle = false;
  for (int tries = 0; tries < 40 && !idle; tries++) {
    bool any = false;
    for (int i = 0; i < 15; i++) { if (t.app->lsp_service->Update()) any = true; SDL_Delay(2); }
    idle = !any;
  }
  assert(idle);
}
REGISTER_TEST(test_app_lsp_update_signals_work);

// A diagnostic per TODO comes in on open, and follows the text as it changes.
void test_app_lsp_diagnostics()
{
  _UseFakeServer();
  TestApp t({{"main.fake", kSource}}, "main.fake");
  Editor *editor = _Open(t);
  const std::vector<LspDiagnostic> *diags = editor->GetDiagnostics();
  assert(diags->size() == 1 && (*diags)[0].msg == "Something to do here");
  assert((*diags)[0].line_start == 3 && (*diags)[0].source == "fake");
  _At(editor, 0, 0);
  t.Type("TODO ");
  assert(t.FramesUntil([&] { return editor->GetDiagnostics()->size() == 2; }, 3000));
  t.Frames(3);  // drawn: squiggles, gutter marks
}
REGISTER_TEST(test_app_lsp_diagnostics);

// One server, two files: each editor shows its own file's diagnostics, not
// the latest the server published (which is for the other file).
void test_app_lsp_diagnostics_per_file()
{
  _UseFakeServer();
  TestApp t({{"main.fake", kSource}, {"other.fake", "TODO one\nTODO two\n"}}, "main.fake");
  Editor *main_editor = _Open(t);
  OpenFile(t.Window(), (t.workspace / "other.fake").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != main_editor; }));
  Editor *other = t.ActiveEditor();
  assert(t.FramesUntil([&] {
    const std::vector<LspDiagnostic> *diags = other->GetDiagnostics();
    return diags && diags->size() == 2;
  }, 3000));
  assert((*other->GetDiagnostics())[0].line_start == 0 && (*other->GetDiagnostics())[1].line_start == 1);

  const std::vector<LspDiagnostic> *diags = main_editor->GetDiagnostics();
  assert(diags && diags->size() == 1 && (*diags)[0].line_start == 3);
  t.Frames(3);  // drawn: both editors' squiggles and gutter marks
}
REGISTER_TEST(test_app_lsp_diagnostics_per_file);

// Completions: asked for with Ctrl+Space, chosen with the arrows, inserted with Enter.
void test_app_lsp_completion()
{
  _UseFakeServer();
  TestApp t({{"main.fake", kSource}}, "main.fake");
  Editor *editor = _Open(t);
  _At(editor, 4, 9);  // end of "fn main()"
  t.Key(SDLK_RETURN);
  t.Type("al");
  t.Key(SDLK_SPACE, SDL_KMOD_CTRL);
  assert(t.FramesUntil([&] { return !editor->lsp_completions.empty(); }, 3000));
  t.Frames(2);  // the popup drawn
  t.Key(SDLK_DOWN);  // "alphabet"
  t.Key(SDLK_RETURN);
  t.Frames(1);
  assert(TestApp::Text(*editor).find("\nalphabet") != std::string::npos);
}
REGISTER_TEST(test_app_lsp_completion);

// Hover and signature help show the server's answers in popups.
void test_app_lsp_hover_and_signature()
{
  _UseFakeServer();
  TestApp t({{"main.fake", kSource}}, "main.fake");
  Editor *editor = _Open(t);
  _At(editor, 1, 6);  // in "total"
  assert(t.Command("editor.action.hover"));
  assert(t.FramesUntil([&] { return editor->show_hover; }, 3000));
  t.Frames(3);
  t.Key(SDLK_ESCAPE);
  assert(!editor->show_hover);

  _At(editor, 2, 11);  // after "add(total, "
  assert(t.Command("editor.action.signatureHelp"));
  assert(t.FramesUntil([&] { return editor->lsp_signature_help.has_value() && editor->show_signature_help; }, 3000));
  assert(editor->lsp_signature_help->active_parameter == 1);
  t.Frames(3);
  t.Key(SDLK_ESCAPE);
  assert(!editor->show_signature_help);
}
REGISTER_TEST(test_app_lsp_hover_and_signature);

// Go to definition jumps to the first line with the word; back returns.
void test_app_lsp_definition_and_back()
{
  _UseFakeServer();
  TestApp t({{"main.fake", kSource}}, "main.fake");
  Editor *editor = _Open(t);
  _At(editor, 2, 1);  // "add" in the call
  assert(t.Command("editor.action.goToDefinition"));
  assert(t.FramesUntil([&] { return t.ActiveEditor()->cursor_a.line == 0; }, 3000));
  assert(t.Command("workbench.action.navigateBack"));
  t.Frames(2);
  assert(t.ActiveEditor()->cursor_a.line == 2);
  assert(t.Command("workbench.action.navigateForward"));
  t.Frames(2);
  assert(t.ActiveEditor()->cursor_a.line == 0);
}
REGISTER_TEST(test_app_lsp_definition_and_back);

// Rename: a prompt for the new name, then the server's edit applied everywhere.
void test_app_lsp_rename()
{
  _UseFakeServer();
  TestApp t({{"main.fake", kSource}}, "main.fake");
  Editor *editor = _Open(t);
  _At(editor, 1, 6);  // "total"
  assert(t.Command("editor.action.rename"));
  assert(t.FramesUntil([&] { return t.Window().lsp_rename.open; }, 3000));
  t.Window().lsp_rename.new_name_input.buf.clear();
  t.Window().lsp_rename.new_name_input.cursor = 0;
  t.Type("sum");
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return TestApp::Text(*editor).find("total") == std::string::npos; }, 3000));
  std::string text = TestApp::Text(*editor);
  assert(text.find("let sum = 42") != std::string::npos && text.find("add(sum, 1)") != std::string::npos);
}
REGISTER_TEST(test_app_lsp_rename);

// Code actions: a menu of the server's fixes; picking one applies its edit.
void test_app_lsp_code_actions()
{
  _UseFakeServer();
  TestApp t({{"main.fake", kSource}}, "main.fake");
  Editor *editor = _Open(t);
  _At(editor, 1, 6);  // "total"
  assert(t.Command("editor.action.codeActions"));
  assert(t.FramesUntil([&] { return t.Window().lsp_code_actions.open; }, 3000));
  assert(t.Window().lsp_code_actions.actions.size() == 2);
  t.Frames(2);
  t.Key(SDLK_RETURN);  // "Uppercase the word"
  assert(t.FramesUntil([&] { return TestApp::Text(*editor).find("let TOTAL = 42") != std::string::npos; }, 3000));

  // The one that runs a command closes the menu too.
  assert(t.Command("editor.action.codeActions"));
  assert(t.FramesUntil([&] { return t.Window().lsp_code_actions.open; }, 3000));
  t.Key(SDLK_DOWN);
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(!t.Window().lsp_code_actions.open);
}
REGISTER_TEST(test_app_lsp_code_actions);

// References list every use; formatting takes trailing spaces off.
void test_app_lsp_references_and_format()
{
  _UseFakeServer();
  TestApp t({{"main.fake", "let total = 1   \ntotal  \n"}}, "main.fake");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  Editor *editor = t.ActiveEditor();
  editor->is_focused = true;
  t.Frames(20);
  _At(editor, 0, 5);
  assert(t.Command("editor.action.findReferences"));
  t.Frames(20);
  assert(t.Command("editor.action.format"));
  assert(t.FramesUntil([&] { return TestApp::Text(*editor) == "let total = 1\ntotal\n"; }, 3000));
}
REGISTER_TEST(test_app_lsp_references_and_format);

// The outline from the server's symbols, and its inlay hints drawn.
void test_app_lsp_symbols_and_inlay_hints()
{
  _UseFakeServer();
  TestApp t({{"main.fake", kSource}}, "main.fake");
  Editor *editor = _Open(t);
  assert(t.Command("outline.focus"));
  t.Frames(10);
  assert(t.FramesUntil([&] { return !editor->lsp_inlay_hints.empty(); }, 3000));
  assert(editor->lsp_inlay_hints[0].label == ": int");
  assert(t.Command("workbench.action.gotoSymbol"));
  t.Frames(10);
  assert(t.Window().symbol_picker.open);
  t.Type("main");
  t.Frames(3);
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return t.ActiveEditor()->cursor_a.line == 4; }, 1000));
}
REGISTER_TEST(test_app_lsp_symbols_and_inlay_hints);

// The server crashing (on a hover, here): a toast says so, once, and a new
// one is started, which gets the open file and diagnoses it again.
void test_app_lsp_server_exit_restarts()
{
  _UseFakeServer(", \"--exit-on\", \"textDocument/hover\"");
  TestApp t({{"main.fake", kSource}}, "main.fake");
  Editor *editor = _Open(t);
  LspClient *lsp = editor->GetLSP();
  assert(lsp);
  // Counted on their way to the toasts, which merge repeats and run out.
  int notices = 0;
  auto show = t.app->lsp_service->on_notice;
  t.app->lsp_service->on_notice = [&notices, show](const std::string &text, bool failed) {
    notices++;
    show(text, failed);
  };
  int owner = 0;
  bool hovered = false, hover_value = true;
  lsp->SendReqHover({.text_document_uri = editor->file_target.filename, .cursor_line = 0, .cursor_column = 4}, &owner,
                    [&](std::optional<LspHoverInfo> info) { hovered = true; hover_value = info.has_value(); });
  assert(t.FramesUntil([&] { return hovered; }, 3000));
  assert(!hover_value);
  assert(notices == 1);
  bool toasted = false;
  for (const Toast &toast : t.Window().toasts.toasts) {
    toasted |= toast.level == Toast::Level::WARN && toast.text.find("exited (code 3); restarting it") != std::string::npos;
  }
  assert(toasted);

  // RESTART_DELAY_MS later, by the real clock.
  bool restarted = t.FramesUntil([&] {
    const std::vector<LspDiagnostic> *diags = editor->GetDiagnostics();
    return lsp->state == LspState::INIT_DONE && diags && !diags->empty();
  }, 5000);
  assert(restarted);
  assert(editor->GetLSP() == lsp);
  assert(notices == 1);
}
REGISTER_TEST(test_app_lsp_server_exit_restarts);

// The outline's filter: what is typed picks the symbols shown, matched as a
// case-insensitive subsequence, in file order; nothing matching shows none.
// Rows are told apart by clicking them: each jumps to its symbol's line.
void test_app_lsp_outline_filter()
{
  _UseFakeServer();
  TestApp t({{"main.fake", "fn ParseHeader()\nfn renderFrame()\nfn parse_body()\nfn Alpha()\nTODO\n"}}, "main.fake");
  Editor *editor = _Open(t);
  RedactorWindow &w = t.Window();
  assert(t.Command("outline.focus"));
  assert(t.FramesUntil([&] { return w.outline.symbols.size() == 4; }, 3000));
  t.Frames(3);

  // The symbols shown, top to bottom: the rows are the pointer elements in
  // the sidebar below the tab bar and the filter. Each is clicked in turn and
  // the line it jumps to read off the cursor (the cursor starts on the last
  // line, which has no symbol).
  const char *names[] = {"ParseHeader", "renderFrame", "parse_body", "Alpha"};
  auto shown = [&] {
    std::vector<std::pair<float, float>> centres;
    for (const auto &[hash, el] : w.focus.elements) {
      float x = el.rect.x + el.rect.w / 2, y = el.rect.y + el.rect.h / 2;
      if (el.pointer_cursor && el.life_count >= 2 && el.rect.w > 0 && el.rect.h > 0 && x > 100 &&
          x < w.layout.sidebar_edge_x && y > 100)
        centres.push_back({x, y});
    }
    std::sort(centres.begin(), centres.end(), [](auto &a, auto &b) { return a.second < b.second; });
    std::string result;
    for (auto [x, y] : centres) {
      _At(editor, 4, 0);
      t.Click(x, y);
      t.Frames(2);
      assert(editor->cursor_a.line >= 0 && editor->cursor_a.line < 4);
      result += std::string(result.empty() ? "" : " ") + names[editor->cursor_a.line];
    }
    return result;
  };
  auto filter = [&](const std::string &text) {
    w.outline.filter.buf.clear();
    w.outline.filter.cursor = 0;
    w.outline.filter.focused = true;
    t.Type(text);
    assert(w.outline.filter.buf == text);
    t.Frames(2);
  };

  assert(shown() == "ParseHeader renderFrame parse_body Alpha");
  // A subsequence: "ae" is in all but Alpha, which has no "e" after its "a".
  filter("ae");
  assert(shown() == "ParseHeader renderFrame parse_body");
  // Mixed case: the query's case doesn't matter, nor the symbol's.
  filter("PaRsE");
  assert(shown() == "ParseHeader parse_body");
  filter("RF");
  assert(shown() == "renderFrame");
  // Nothing matches: no row at all.
  filter("zzz");
  assert(shown().empty());
  // Cleared: all again.
  filter("");
  assert(shown() == "ParseHeader renderFrame parse_body Alpha");
}
REGISTER_TEST(test_app_lsp_outline_filter);

// The quick-fix lightbulb end to end against the fake server: it appears after
// the cursor settles on a diagnostic line and the server returns code actions,
// clicking it (via the preview) opens the menu, and leaving the line clears it.
void test_app_lsp_code_action_lightbulb()
{
  _UseFakeServer();
  TestApp t({{"main.fake", kSource}}, "main.fake");
  Editor *editor = _Open(t);  // diagnostic on line 3 is in

  // Off the diagnostic line: no bulb, and nothing is requested.
  _At(editor, 0, 0);
  t.Frames(5);
  assert(!editor->HasCodeActionLightbulb());

  // On the diagnostic line: after the debounce + server reply, the bulb lights.
  _At(editor, 3, 0);
  assert(t.FramesUntil([&] { return editor->HasCodeActionLightbulb(); }, 3000));

  // Acting on the bulb hands the fetched actions to the code-action menu.
  RedactorWindow &w = t.Window();
  assert(editor->OpenCodeActionsFromPreview());
  t.Frames(2);
  assert(w.lsp_code_actions.open && !w.lsp_code_actions.actions.empty());
  w.lsp_code_actions.open = false;

  // Leaving the diagnostic line clears the bulb again.
  _At(editor, 0, 0);
  assert(t.FramesUntil([&] { return !editor->HasCodeActionLightbulb(); }, 1000));
}
REGISTER_TEST(test_app_lsp_code_action_lightbulb);

// Find All References fills its own panel (grouped, with the symbol and counts),
// jumps on demand, and does not clobber the text-search view.
void test_app_lsp_references_panel()
{
  _UseFakeServer();
  TestApp t({{"main.fake", kSource}}, "main.fake");
  Editor *editor = _Open(t);
  RedactorWindow &w = t.Window();

  // A text search is in place; references must not overwrite it.
  w.search_view.query_input.buf = "mysearch";
  w.search_view.results.push_back(SearchResult{"x", 1, 0, "a line"});

  // Cursor on "total" (line 1, col 4) -> two references (lines 1 and 2).
  _At(editor, 1, 4);
  assert(t.Command("editor.action.findReferences"));
  assert(t.FramesUntil([&] { return !w.references_view.hits.empty(); }, 3000));

  assert(w.references_view.hits.size() == 2);
  assert(w.references_view.symbol == "total");
  assert(w.sidebar_view == SidebarViewKind::REFERENCES);
  // Sorted by line (stored 1-based): file lines 2 and 3.
  assert(w.references_view.hits[0].line == 2 && w.references_view.hits[1].line == 3);
  assert(w.references_view.hits[0].length == 5);  // len("total"), for the highlight

  // The text search is untouched.
  assert(w.search_view.query_input.buf == "mysearch" && w.search_view.results.size() == 1);

  // Jumping to the second hit moves the cursor to that reference.
  w.references_view.pending_jump = w.references_view.hits[1];
  t.Frames(2);
  assert(t.ActiveEditor()->cursor_a.line == 2);  // 0-based line of file line 3
}
REGISTER_TEST(test_app_lsp_references_panel);

// The References panel takes keyboard focus on open: Up/Down move the selection
// (wrapping), Enter jumps while keeping focus, and Escape releases it.
void test_app_lsp_references_panel_keyboard()
{
  _UseFakeServer();
  TestApp t({{"main.fake", kSource}}, "main.fake");
  Editor *editor = _Open(t);
  RedactorWindow &w = t.Window();

  _At(editor, 1, 4);  // on "total" -> two references
  assert(t.Command("editor.action.findReferences"));
  assert(t.FramesUntil([&] { return w.references_view.hits.size() == 2; }, 3000));
  assert(w.references_view.focused && w.references_view.selected == 0);

  t.Key(SDLK_DOWN);
  assert(w.references_view.selected == 1);
  t.Key(SDLK_DOWN);
  assert(w.references_view.selected == 0);   // wrapped past the end
  t.Key(SDLK_UP);
  assert(w.references_view.selected == 1);   // wrapped back

  // Enter jumps to the selected reference (file line 3 -> 0-based line 2) and
  // keeps focus so the next Up/Down keeps walking.
  t.Key(SDLK_RETURN);
  t.Frames(2);
  assert(t.ActiveEditor()->cursor_a.line == 2);
  assert(w.references_view.focused);

  // Escape releases focus; the panel no longer eats arrow keys.
  t.Key(SDLK_ESCAPE);
  assert(!w.references_view.focused);
  int before = w.references_view.selected;
  t.Key(SDLK_DOWN);
  assert(w.references_view.selected == before);
}
REGISTER_TEST(test_app_lsp_references_panel_keyboard);
