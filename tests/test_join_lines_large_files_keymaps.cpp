// Join lines (Ctrl+J), very large files, and what the keymap presets bind for
// the #468 editor features. Written ahead of the implementation: these tests
// are its checklist.
//
// Contract for the implementation
// --------------------------------
// Join lines:
//   void Editor::JoinLines();                       joins at every cursor/selection, one undo step; no-op when read-only or diff
//   command "editor.action.joinLines"               title "Join Lines", category "Editor", .when = _EditorHasKeys, false without an editor
//   default shortcut of editor.action.joinLines     "Ctrl+J" (no Cmd+J: the keymap has no Ctrl->Cmd mapping on macOS)
//   semantics                                       the break + the next line's leading blanks become one space; no space when the next
//                                                   line is blank, starts with ')' or ']', or the current line is empty or ends in a blank
//   cursor after a join (no selection)              {line, length of the line before the join} = the join point, before any added space
//   a selection over lines first..last (last>first) joins them all; the selection keeps its start, its end moves with its text
//   a selection within one line                     joins that line with the next
//   multi-cursor                                    each cursor joins its line; cursors whose joins touch merge into one join
//   last line                                       nothing happens, the buffer stays clean, nothing goes on the undo stack
// Large files:
//   U64  EditorConfig::large_file_threshold         bytes; default 20 MiB (20 * 1024 * 1024); 0 = no size limit; TOML [editor] large_file_threshold
//   U64  Editor::large_file_threshold               set from the config by Editor::apply_default_settings (so it is there before the file loads)
//   bool Editor::is_large_file                      set on load: file bytes > large_file_threshold (when non-zero), or any line longer than
//                                                   Editor::LONG_LINE_THRESHOLD
//   static constexpr U64 Editor::LONG_LINE_THRESHOLD  bytes in one line that make a file large (suggested 256 KiB; tests only need 10 MB > it > 4 KB)
//   large-file mode                                 no syntax highlighting (no tree-sitter parse; GetHighlights gives the plain one-color
//                                                   segments), and it survives edits and Rehighlight()
//   per-frame cost                                  drawing (incl. whitespace marks, indent guides, word wrap) and GetHighlights do no
//                                                   whole-buffer or whole-line work: only the visible lines / visible part of a line
// Other #468 commands, as their own tests define them (test_bookmarks.cpp, test_print.cpp,
// test_hex_view.cpp, test_sticky_scroll_breadcrumbs.cpp); only their keys per preset are checked here:
//   command "editor.action.toggleBookmark"          "Ctrl+F2"
//   command "editor.action.nextBookmark"            "Ctrl+K Ctrl+N"   (F2 stays editor.action.rename)
//   command "editor.action.previousBookmark"        "Ctrl+K Ctrl+P"
//   command "workbench.action.print"                "Ctrl+Alt+P" in every preset (Ctrl+P stays the file switcher)
//   commands "view.reopenAsHex", "view.reopenAsText", "editor.action.toggleStickyScroll",
//            "editor.action.toggleBreadcrumbs"      no shortcut in any preset
//   (existing, unchanged: "editor.action.toggleWhitespace", "editor.action.toggleIndentGuides", no shortcut in any preset)
// Keymap presets (Config::ApplyKeymapPreset):
//   "sublime"                                       Sublime's own bookmark keys: nextBookmark "F2", previousBookmark "Shift+F2"
//                                                   (toggle stays Ctrl+F2); editor.action.rename moved off F2 (unbound or another
//                                                   key); Ctrl+J stays joinLines (Sublime's own)
//   "emacs"                                         editor.action.joinLines unbound (C-j is newline-and-indent in Emacs, and M-^
//                                                   joins with the line above: neither is this command); Ctrl+J runs nothing
//   "vim"                                           nothing new: Ctrl+J stays joinLines (vim's J is the vim mode's, see VimEngine)
//   no preset binds anything else to Ctrl+J (but emacs), Ctrl+F2, Ctrl+K Ctrl+N/P (but sublime may drop them), Ctrl+Alt+P

#include "test_app.hpp"
#include "Redactor/Config.hpp"
#include "Redactor/Keymap.hpp"
#include "Services/Command.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <set>

namespace {

using Clock = std::chrono::steady_clock;

double _MsSince(Clock::time_point since)
{
  return std::chrono::duration<double, std::milli>(Clock::now() - since).count();
}

// A time limit, stretched under AddressSanitizer: Linux CI runs these tests in
// a Debug+ASan build, several times slower than a plain Debug build, where a
// 50 MB file took over 15 s to open while a plain build takes a few.
#if defined(__SANITIZE_ADDRESS__)
constexpr double SLOWDOWN = 4;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
constexpr double SLOWDOWN = 4;
#else
constexpr double SLOWDOWN = 1;
#endif
#else
constexpr double SLOWDOWN = 1;
#endif

double _Limit(double ms) { return ms * SLOWDOWN; }

Editor *_Open(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }, 2000));
  t.Frames(3);
  return t.ActiveEditor();
}

// Opens `rel` from the workspace in the window and waits for its editor.
Editor *_OpenAnother(TestApp &t, const std::string &rel)
{
  std::string path = (t.workspace / rel).string();
  OpenFile(t.Window(), path);
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor()->file_target.filename == path; }, 2000));
  t.Frames(2);
  return t.ActiveEditor();
}

void _At(Editor *ed, int line, int column)
{
  ed->extra_cursors.clear();
  ed->cursor_a = ed->cursor_b = {line, column};
}

// The whole text replaced by `text` (an undoable edit of its own).
void _SetText(Editor *ed, const std::string &text)
{
  ed->extra_cursors.clear();
  ed->SelectAll();
  ed->Insert(text);
  assert(TestApp::Text(*ed) == text);
}

bool _Is(BufferCurs c, int line, int column) { return c.line == line && c.column == column; }

// The colors the highlights give lines [from, to).
std::set<Rgba> _Colors(Editor *ed, I32 from, I32 to)
{
  std::set<Rgba> colors;
  const std::vector<TextLine> &lines = ed->GetHighlights();
  for (I32 l = from; l < to && l < (I32)lines.size(); l++) {
    for (const TextSeg &seg : lines[l].segments) colors.insert(seg.color);
  }
  return colors;
}

// The rects DrawContent emits (the text view alone, as the window draws it).
std::vector<GfxCmd> _Rects(TestApp &t, Editor *ed)
{
  GfxBuffer buf = {};
  GfxBuilder gfx = GfxBuilder::Begin(&buf);
  ed->DrawContent(gfx, t.Window().res.pack);
  std::vector<GfxCmd> rects;
  for (const GfxCmd &cmd : buf.commands) {
    if (cmd.type == GfxCmd::Type::RECT) rects.push_back(cmd);
  }
  return rects;
}

// Milliseconds for `n` DrawContent calls.
double _DrawMs(TestApp &t, Editor *ed, int n)
{
  Clock::time_point start = Clock::now();
  for (int i = 0; i < n; i++) _Rects(t, ed);
  return _MsSince(start);
}

// `lines` lines of C++, 50 bytes each (a million: 50 MB), indented in blocks
// of 100 lines so indent guides have something to draw.
std::string _BigCpp(size_t lines)
{
  std::string text;
  text.reserve(lines * 50);
  char line[64];
  for (size_t i = 0; i < lines; i++) {
    if (i % 100 == 0) {
      text += "void f() {                                       \n";
    } else if (i % 100 == 99) {
      text += "}                                                \n";
    } else {
      std::snprintf(line, sizeof(line), "    int v_%07zu = %07zu; // padding_padding__\n", i, i);
      text += line;
    }
  }
  return text;
}

// What `shortcut` runs in `keys`: the commands of a complete match, nothing
// if it isn't one (also nothing when it only starts a longer sequence: then
// it would wait for another key instead of running).
std::vector<std::string> _Resolve(Keymap &keys, std::string_view shortcut)
{
  std::optional<KeySequence> seq = ParseKeySequence(shortcut);
  assert(seq);
  keys.Reset();
  Keymap::Result result;
  for (const KeyChord &chord : *seq) result = keys.Feed(chord);
  keys.Reset();
  if (result.kind != Keymap::Result::Kind::COMMANDS || result.feed_again) return {};
  return result.commands;
}

using Ids = std::vector<std::string>;

// The window's keymap with `preset` applied.
Keymap &_Preset(TestApp &t, const char *preset)
{
  t.app->config.ApplyKeymapPreset(preset);
  return t.Window().Keys();
}

} // namespace

// ---------------------------------------------------------------------------
// Join lines

// Ctrl+J used to do nothing at all (it was only the second key of Ctrl+K
// Ctrl+J, unfold all). Now the command joins the cursor's line with the next:
// the break and the next line's indentation become one space, the cursor
// lands on the join, and one undo puts it all back.
void test_join_lines_joins_the_next_line()
{
  TestApp t({{"a.txt", "foo\n    bar\nbaz\n"}}, "a.txt");
  Editor *ed = _Open(t);
  _At(ed, 0, 1);
  assert(t.Command("editor.action.joinLines"));
  assert(TestApp::Text(*ed) == "foo bar\nbaz\n");
  assert(_Is(ed->cursor_a, 0, 3) && _Is(ed->cursor_b, 0, 3));
  assert(ed->is_dirty);

  assert(t.Command("editor.action.joinLines"));
  assert(TestApp::Text(*ed) == "foo bar baz\n");
  assert(_Is(ed->cursor_a, 0, 7));

  // Each join is its own undo step, and only one.
  assert(t.Command("editor.action.undo"));
  assert(TestApp::Text(*ed) == "foo bar\nbaz\n");
  assert(t.Command("editor.action.undo"));
  assert(TestApp::Text(*ed) == "foo\n    bar\nbaz\n");
}
REGISTER_TEST(test_join_lines_joins_the_next_line);

// The space rule, as VS Code and Sublime do it: none where it would be a
// stray blank (an empty or blank line, a closing bracket, a line that already
// ends in a blank). Tabs count as indentation too.
void test_join_lines_space_rules()
{
  struct Case
  {
    const char *before;
    const char *after;
    int column; // where the cursor lands on line 0
  };
  const Case cases[] = {
    {"a\n\t\tb\n", "a b\n", 1},       // tabs of indentation go too
    {"a \n  b\n", "a b\n", 2},        // the current line ends in a space: no second one
    {"a\t\n  b\n", "a\tb\n", 2},      // ...or in a tab
    {"foo(\n  )\n", "foo()\n", 4},    // a closing parenthesis
    {"x = [\n]\n", "x = []\n", 5},    // a closing bracket
    {"a\n\nb\n", "a\nb\n", 1},        // an empty next line: just the break goes
    {"a\n    \nb\n", "a\nb\n", 1},    // a blank one: its blanks go with it
    {"\n  b\n", "b\n", 0},            // an empty current line: no leading space
    {"a\nb", "a b", 1},               // the next line is the last, without a break
  };
  TestApp t({{"a.txt", "x\n"}}, "a.txt");
  Editor *ed = _Open(t);
  for (const Case &c : cases) {
    _SetText(ed, c.before);
    _At(ed, 0, 0);
    assert(t.Command("editor.action.joinLines"));
    if (TestApp::Text(*ed) != c.after) printf("join of \"%s\" gave \"%s\"\n", c.before, TestApp::Text(*ed).c_str());
    assert(TestApp::Text(*ed) == c.after);
    assert(_Is(ed->cursor_a, 0, c.column) && _Is(ed->cursor_b, 0, c.column));
  }
}
REGISTER_TEST(test_join_lines_space_rules);

// On the last line there is nothing to join: no change, no dirty flag, no
// empty undo step (undo afterwards doesn't touch the text).
void test_join_lines_last_line_is_a_no_op()
{
  TestApp t({{"a.txt", "a\nb"}}, "a.txt");
  Editor *ed = _Open(t);
  _At(ed, 1, 1);
  t.Command("editor.action.joinLines");
  assert(TestApp::Text(*ed) == "a\nb");
  assert(!ed->is_dirty);
  assert(_Is(ed->cursor_a, 1, 1));
  t.Command("editor.action.undo");
  assert(TestApp::Text(*ed) == "a\nb");

  // The empty line after a final break is a last line too.
  _SetText(ed, "a\nb\n");
  _At(ed, 2, 0);
  t.Command("editor.action.joinLines");
  assert(TestApp::Text(*ed) == "a\nb\n");
}
REGISTER_TEST(test_join_lines_last_line_is_a_no_op);

// A selection over several lines joins them all into one, as one undo step;
// the selection still covers the same text. A selection inside one line
// joins that line with the next, like a cursor.
void test_join_lines_selection()
{
  const std::string text = "a\n  b\n  c\nd\n";
  TestApp t({{"a.txt", text}}, "a.txt");
  Editor *ed = _Open(t);
  ed->cursor_b = {0, 0};
  ed->cursor_a = {2, 3};
  assert(t.Command("editor.action.joinLines"));
  assert(TestApp::Text(*ed) == "a b c\nd\n");
  assert(_Is(ed->cursor_b, 0, 0) && _Is(ed->cursor_a, 0, 5));
  assert(t.Command("editor.action.undo"));
  assert(TestApp::Text(*ed) == text);

  // Selected bottom-up: the same lines join.
  ed->cursor_a = {0, 0};
  ed->cursor_b = {2, 3};
  assert(t.Command("editor.action.joinLines"));
  assert(TestApp::Text(*ed) == "a b c\nd\n");
  assert(t.Command("editor.action.undo"));

  ed->cursor_b = {0, 0};
  ed->cursor_a = {0, 1};
  assert(t.Command("editor.action.joinLines"));
  assert(TestApp::Text(*ed) == "a b\n  c\nd\n");
}
REGISTER_TEST(test_join_lines_selection);

// Every cursor joins its own line, all in one undo step, and each cursor ends
// on its own join. Cursors on neighbouring lines make one longer join.
void test_join_lines_multi_cursor()
{
  const std::string text = "a\n  b\nc\n  d\n";
  TestApp t({{"a.txt", text}}, "a.txt");
  Editor *ed = _Open(t);
  _At(ed, 0, 0);
  ed->extra_cursors = {{{2, 0}, {2, 0}}};
  assert(t.Command("editor.action.joinLines"));
  assert(TestApp::Text(*ed) == "a b\nc d\n");
  std::vector<CursorPair> all = ed->GetAllCursors();
  assert(all.size() == 2);
  assert(_Is(all[0].active, 0, 1) && _Is(all[1].active, 1, 1));
  assert(t.Command("editor.action.undo"));
  assert(TestApp::Text(*ed) == text);

  _SetText(ed, "a\nb\nc\nd\n");
  _At(ed, 0, 0);
  ed->extra_cursors = {{{1, 0}, {1, 0}}};
  assert(t.Command("editor.action.joinLines"));
  assert(TestApp::Text(*ed) == "a b c\nd\n");
}
REGISTER_TEST(test_join_lines_multi_cursor);

// The key itself, pressed in the editor: Ctrl+J joins; Ctrl+K Ctrl+J is
// still unfold all and joins nothing.
void test_join_lines_ctrl_j()
{
  const std::string text = "a\n    b\n    c\nd\n";
  TestApp t({{"a.txt", text}}, "a.txt");
  Editor *ed = _Open(t);
  assert(t.Window().EditorHasKeys());
  assert(t.Window().Keys().ShortcutText("editor.action.joinLines") == "Ctrl+J");

  ed->FoldAll();
  assert(!ed->folded_lines.empty());
  t.Key(SDLK_K, SDL_KMOD_LCTRL);
  t.Key(SDLK_J, SDL_KMOD_LCTRL);
  assert(ed->folded_lines.empty());
  assert(TestApp::Text(*ed) == text);

  _At(ed, 1, 0);
  t.Key(SDLK_J, SDL_KMOD_LCTRL);
  assert(TestApp::Text(*ed) == "a\n    b c\nd\n");
  assert(_Is(ed->cursor_a, 1, 5));
}
REGISTER_TEST(test_join_lines_ctrl_j);

// No editor, no join.
void test_join_lines_needs_an_editable_editor()
{
  TestApp t;
  assert(!t.Window().GetEditor());
  assert(!t.Command("editor.action.joinLines"));
}
REGISTER_TEST(test_join_lines_needs_an_editable_editor);

// A read-only pane (a merge view's side) is left alone.
void test_join_lines_read_only()
{
  TestApp t({{"a.txt", "a\nb\n"}}, "a.txt");
  Editor *ed = _Open(t);
  ed->read_only = true;
  _At(ed, 0, 0);
  ed->JoinLines();
  assert(TestApp::Text(*ed) == "a\nb\n");
  assert(!ed->is_dirty);
}
REGISTER_TEST(test_join_lines_read_only);

// ---------------------------------------------------------------------------
// Very large files

// The size limit is a setting, saved like the others; 20 MiB unless changed.
void test_large_file_threshold_setting()
{
  Config defaults;
  assert(defaults.editor.large_file_threshold == 20ull * 1024 * 1024);

  Config cfg;
  cfg.editor.large_file_threshold = 5ull * 1024 * 1024;
  std::string path = (TestTempDir("cfg_large") / "redactor.toml").string();
  assert(cfg.Save(path));
  auto loaded = Config::Load(path);
  assert(std::holds_alternative<Config>(loaded));
  assert(std::get<Config>(loaded).editor.large_file_threshold == 5ull * 1024 * 1024);
  assert(TestApp::ReadFile(path).find("large_file_threshold") != std::string::npos);

  cfg.editor.large_file_threshold = 0;  // no limit
  assert(cfg.Save(path));
  loaded = Config::Load(path);
  assert(std::holds_alternative<Config>(loaded));
  assert(std::get<Config>(loaded).editor.large_file_threshold == 0);
}
REGISTER_TEST(test_large_file_threshold_setting);

// A file over the limit opens without syntax highlighting (tree-sitter would
// parse the whole file on open and on every edit): every line is the plain
// text color. Under the limit, or with no limit, it is highlighted as before.
// An edit or a theme change doesn't bring the highlighting back.
void test_large_file_skips_highlighting()
{
  std::string code;
  while (code.size() < 4096) code += "int main() { return 0; } // a comment\n";
  const std::string tiny = "int main() { return 0; } // a comment\n";
  TestApp t({{"tiny.cpp", tiny}, {"big.cpp", code}, {"also_big.cpp", code}}, "tiny.cpp");
  t.app->config.editor.large_file_threshold = 1024;

  Editor *small = _OpenAnother(t, "tiny.cpp");
  // (opened before the threshold changed, but it is under it anyway)
  assert(!small->is_large_file);
  assert(_Colors(small, 0, 1).size() >= 2);

  Editor *big = _OpenAnother(t, "big.cpp");
  assert(big->large_file_threshold == 1024);
  assert(big->is_large_file);
  assert(_Colors(big, 0, (I32)big->buffer.lines.size()).size() == 1);

  _At(big, 0, 0);
  t.Type("x");
  assert(big->buffer.lines[0].data.starts_with("xint"));
  assert(big->is_large_file && _Colors(big, 0, 3).size() == 1);
  big->Rehighlight();
  assert(_Colors(big, 0, 3).size() == 1);

  // No limit: the same file is highlighted.
  t.app->config.editor.large_file_threshold = 0;
  Editor *unlimited = _OpenAnother(t, "also_big.cpp");
  assert(!unlimited->is_large_file);
  assert(_Colors(unlimited, 0, 1).size() >= 2);
}
REGISTER_TEST(test_large_file_skips_highlighting);

// A 50 MB, million-line file opens in reasonable time even in Debug, and is
// usable: Ctrl+End goes to the end (scrolling there), typing and undo there
// each take well under a few seconds. Before, opening shaped every line for
// the widest-line scan and rebuilt a million highlight lines several times a
// frame.
void test_large_file_opens_and_edits()
{
  const size_t line_count = 1000000;
  std::string text = _BigCpp(line_count);
  assert(text.size() >= 49 * 1000 * 1000);

  Clock::time_point start = Clock::now();
  TestApp t({{"big.cpp", text}}, "big.cpp");
  text.clear();
  text.shrink_to_fit();
  Editor *ed = _Open(t);
  double open_ms = _MsSince(start);
  printf("open: %.0f ms\n", open_ms);
  assert(open_ms < _Limit(15000));
  assert(ed->buffer.lines.size() == line_count + 1);
  assert(ed->is_large_file);  // 50 MB is over the default 20 MiB

  start = Clock::now();
  t.Key(SDLK_END, SDL_KMOD_LCTRL);
  assert(ed->cursor_a.line == (I32)line_count);
  assert(ed->target_scroll > 0);
  t.Frames(2);
  assert(_MsSince(start) < _Limit(3000));

  start = Clock::now();
  t.Type("x");
  assert(ed->buffer.lines.back().data == "x");
  assert(_MsSince(start) < _Limit(3000));

  start = Clock::now();
  assert(t.Command("editor.action.undo"));
  assert(ed->buffer.lines.back().data.empty());
  assert(ed->buffer.lines.size() == line_count + 1);
  assert(_MsSince(start) < _Limit(3000));
}
REGISTER_TEST(test_large_file_opens_and_edits);

// One 10 MB line (minified JSON, say) opens and is usable: End goes to its
// end, a character typed there and undone, each quickly. The long line alone
// makes it a large file (no highlighting), though it is under the size limit.
void test_large_file_one_long_line()
{
  std::string text = "[";
  while (text.size() < 10 * 1000 * 1000) text += "\"ab cd\", ";
  text += "1]\n";
  const size_t line_bytes = text.size() - 1;

  Clock::time_point start = Clock::now();
  TestApp t({{"long.json", text}}, "long.json");
  text.clear();
  text.shrink_to_fit();
  Editor *ed = _Open(t);
  double open_ms = _MsSince(start);
  printf("open: %.0f ms\n", open_ms);
  assert(open_ms < _Limit(15000));
  assert(ed->buffer.lines.size() == 2 && ed->buffer.lines[0].data.size() == line_bytes);
  assert(ed->is_large_file);
  assert(_Colors(ed, 0, 1).size() == 1);

  start = Clock::now();
  _At(ed, 0, 0);
  t.Key(SDLK_END);
  assert(_Is(ed->cursor_a, 0, (int)line_bytes));
  assert(ed->target_scroll_x > 0);
  t.Frames(2);
  assert(_MsSince(start) < _Limit(3000));

  start = Clock::now();
  t.Type("x");
  assert(ed->buffer.lines[0].data.size() == line_bytes + 1 && ed->buffer.lines[0].data.back() == 'x');
  assert(_MsSince(start) < _Limit(3000));

  start = Clock::now();
  assert(t.Command("editor.action.undo"));
  assert(ed->buffer.lines[0].data.size() == line_bytes);
  assert(_MsSince(start) < _Limit(3000));
}
REGISTER_TEST(test_large_file_one_long_line);

// Whitespace marks on a 10 MB line mark only what is on screen: a bounded
// number of rects, drawn quickly, unwrapped and wrapped (before, every byte
// of the line was looked at, every frame).
void test_large_file_long_line_marks_only_what_shows()
{
  std::string text;
  while (text.size() < 10 * 1000 * 1000) text += "ab cd ef ";
  text += "\n";
  TestApp t({{"long.txt", text}}, "long.txt");
  text.clear();
  text.shrink_to_fit();
  Editor *ed = _Open(t);
  ed->word_wrap = false;
  ed->show_whitespace = true;
  ed->show_indent_guides = true;
  _Rects(t, ed);  // the first draw may fill caches

  double ms = _DrawMs(t, ed, 5);
  size_t rects = _Rects(t, ed).size();
  printf("unwrapped: %.0f ms for 5 draws, %zu rects\n", ms, rects);
  assert(rects < 3000);
  assert(ms < _Limit(2500));

  ed->word_wrap = true;
  _Rects(t, ed);
  ms = _DrawMs(t, ed, 5);
  rects = _Rects(t, ed).size();
  printf("wrapped: %.0f ms for 5 draws, %zu rects\n", ms, rects);
  assert(rects < 3000);
  assert(ms < _Limit(2500));

  // Scrolled into the middle of the line, the marks are still there (and
  // still only the visible ones).
  ed->word_wrap = false;
  ed->view.scroll_x = ed->target_scroll_x = 5000000.0f;
  rects = _Rects(t, ed).size();
  assert(rects > 10 && rects < 3000);
}
REGISTER_TEST(test_large_file_long_line_marks_only_what_shows);

// Drawing a million-line file costs about what drawing a small one does,
// with whitespace marks and indent guides on: no whole-file work per frame
// (GetHighlights rebuilt a plain line for every line of the file on each
// call). The main loop too: frames of the big file aren't much slower.
void test_large_file_draw_cost_is_per_screen()
{
  std::string small;
  for (int i = 0; i < 200; i++) small += "    int v = " + std::to_string(i) + ";\n";
  std::string big = _BigCpp(1000000);
  TestApp t({{"small.cpp", small}, {"big.cpp", big}}, "small.cpp");
  big.clear();
  big.shrink_to_fit();

  Editor *s = _Open(t);
  s->show_whitespace = s->show_indent_guides = true;
  _Rects(t, s);
  double small_draw = _DrawMs(t, s, 10);
  Clock::time_point start = Clock::now();
  t.Frames(10);
  double small_frames = _MsSince(start);

  Editor *b = _OpenAnother(t, "big.cpp");
  b->show_whitespace = b->show_indent_guides = true;
  _At(b, 500000, 0);
  b->CenterScrollToCursor();
  t.Frames(3);
  _Rects(t, b);
  double big_draw = _DrawMs(t, b, 10);
  start = Clock::now();
  t.Frames(10);
  double big_frames = _MsSince(start);

  printf("draw: small %.0f ms, big %.0f ms; frames: small %.0f ms, big %.0f ms\n", small_draw, big_draw, small_frames,
         big_frames);
  // Generous: up to 4x plus 50 ms a draw/frame of slack for Debug and noise.
  assert(big_draw < small_draw * 4 + 10 * 50);
  assert(big_frames < small_frames * 4 + 10 * 50);
  assert(!_Rects(t, b).empty());
}
REGISTER_TEST(test_large_file_draw_cost_is_per_screen);

// ---------------------------------------------------------------------------
// Keymap presets

// What each preset binds for join lines and the bookmarks: each key runs
// exactly the expected command, nothing else shares it, and none of them is
// the start of a longer sequence that would make it wait. Ctrl+K Ctrl+J is
// unfold all everywhere it was. F2 is rename (VS Code) except in sublime,
// where it is Sublime's next bookmark (and Shift+F2 the previous one).
void test_keymap_presets_join_lines_and_bookmarks()
{
  TestApp t;
  const std::string rename = "editor.action.rename";
  const std::string join = "editor.action.joinLines";
  const std::string toggle = "editor.action.toggleBookmark";
  const std::string next = "editor.action.nextBookmark";
  const std::string prev = "editor.action.previousBookmark";
  const std::string unfold = "editor.action.unfoldAll";

  for (const char *preset : {"standard", "vim"}) {
    Keymap &keys = _Preset(t, preset);
    assert(_Resolve(keys, "Ctrl+J") == Ids{join});
    assert(_Resolve(keys, "Ctrl+K Ctrl+J") == Ids{unfold});
    assert(_Resolve(keys, "Ctrl+F2") == Ids{toggle});
    assert(_Resolve(keys, "Ctrl+K Ctrl+N") == Ids{next});
    assert(_Resolve(keys, "Ctrl+K Ctrl+P") == Ids{prev});
    assert(_Resolve(keys, "F2") == Ids{rename});
    assert(_Resolve(keys, "Shift+F2").empty());
    assert(keys.ShortcutText(join) == "Ctrl+J");
  }

  Keymap &sublime = _Preset(t, "sublime");
  assert(_Resolve(sublime, "Ctrl+J") == Ids{join});
  assert(_Resolve(sublime, "Ctrl+K Ctrl+J") == Ids{unfold});
  assert(_Resolve(sublime, "Ctrl+F2") == Ids{toggle});
  assert(_Resolve(sublime, "F2") == Ids{next});
  assert(_Resolve(sublime, "Shift+F2") == Ids{prev});
  for (const KeySequence &keys : sublime.BindingsFor(rename)) assert(FormatKeySequence(keys) != "F2");  // moved off F2

  Keymap &emacs = _Preset(t, "emacs");
  assert(emacs.ShortcutText(join).empty());
  assert(_Resolve(emacs, "Ctrl+J").empty());
  assert(_Resolve(emacs, "Ctrl+F2") == Ids{toggle});
  assert(_Resolve(emacs, "Ctrl+K Ctrl+N") == Ids{next});
  assert(_Resolve(emacs, "Ctrl+K Ctrl+P") == Ids{prev});
  assert(_Resolve(emacs, "F2") == Ids{rename});
  // Join lines is still there, from the palette.
  assert(t.app->commands.Get(join));
}
REGISTER_TEST(test_keymap_presets_join_lines_and_bookmarks);

// A plugin that reloads registers its commands again under the same ids: the
// count stays the same, but a changed shortcut must still reach the keys.
void test_keymap_follows_reregistered_command()
{
  TestApp t;
  const std::string id = "test.plugin.reloadedCommand";
  t.app->commands.Register(Command{.id = id, .title = "Reloaded", .category = {}, .default_shortcut = "Ctrl+Alt+F9"});
  Keymap &keys = t.Window().Keys();
  assert(_Resolve(keys, "Ctrl+Alt+F9") == Ids{id});

  t.app->commands.Register(Command{.id = id, .title = "Reloaded", .category = {}, .default_shortcut = "Ctrl+Alt+F10"});
  Keymap &again = t.Window().Keys();
  assert(_Resolve(again, "Ctrl+Alt+F10") == Ids{id});
  assert(_Resolve(again, "Ctrl+Alt+F9").empty());
}
REGISTER_TEST(test_keymap_follows_reregistered_command);

// Whatever key a preset gives join lines, the bookmarks, print or the
// toggles, that key runs that command alone: no other command shares it or
// starts a sequence with it.
void test_keymap_presets_no_shadowing()
{
  TestApp t;
  const char *ids[] = {
    "editor.action.joinLines", "editor.action.toggleBookmark", "editor.action.nextBookmark",
    "editor.action.previousBookmark", "editor.action.toggleWhitespace", "editor.action.toggleIndentGuides",
    "workbench.action.print",
  };
  for (const char *preset : {"standard", "vim", "emacs", "sublime"}) {
    Keymap &keys = _Preset(t, preset);
    for (const char *id : ids) {
      assert(t.app->commands.Get(id));
      for (const KeySequence &seq : keys.BindingsFor(id)) {
        std::string shortcut = FormatKeySequence(seq);
        Ids got = _Resolve(keys, shortcut);
        if (got != Ids{id}) printf("%s: %s runs %zu commands, not just %s\n", preset, shortcut.c_str(), got.size(), id);
        assert(got == Ids{id});
      }
    }
  }
}
REGISTER_TEST(test_keymap_presets_no_shadowing);

// The view toggles and the hex reopen have no shortcut in any preset (none
// of the editors these presets copy has one by default): they run from the
// palette and menus. Print is Ctrl+Alt+P everywhere; Ctrl+P is never print:
// it stays the file switcher (unbound in emacs, where Ctrl+X Ctrl+F is).
void test_keymap_presets_leave_feature_toggles_unbound()
{
  TestApp t;
  const char *ids[] = {
    "editor.action.toggleWhitespace", "editor.action.toggleIndentGuides", "view.reopenAsHex",
    "view.reopenAsText",              "editor.action.toggleStickyScroll", "editor.action.toggleBreadcrumbs",
  };
  for (const char *preset : {"standard", "vim", "emacs", "sublime"}) {
    Keymap &keys = _Preset(t, preset);
    for (const char *id : ids) {
      assert(t.app->commands.Get(id));
      if (!keys.ShortcutText(id).empty()) printf("%s: %s is %s\n", preset, id, keys.ShortcutText(id).c_str());
      assert(keys.ShortcutText(id).empty());
    }
    assert(keys.ShortcutText("workbench.action.print") == "Ctrl+Alt+P");
    assert(_Resolve(keys, "Ctrl+Alt+P") == Ids{"workbench.action.print"});
    Ids ctrl_p = _Resolve(keys, "Ctrl+P");
    assert(std::find(ctrl_p.begin(), ctrl_p.end(), "workbench.action.print") == ctrl_p.end());
    if (std::string(preset) == "emacs") assert(ctrl_p.empty());
    else assert(ctrl_p == Ids{"workbench.action.toggleFuzzySwitcher"});
  }
}
REGISTER_TEST(test_keymap_presets_leave_feature_toggles_unbound);

// The preset's bindings are what the keys do in the editor: in sublime, F2
// goes to the next bookmark instead of opening rename; in emacs, Ctrl+J
// leaves the text alone.
void test_keymap_presets_in_the_editor()
{
  TestApp t({{"a.txt", "one\ntwo\nthree\n"}}, "a.txt");
  Editor *ed = _Open(t);
  RedactorWindow &w = t.Window();

  t.app->config.ApplyKeymapPreset("sublime");
  _At(ed, 0, 0);
  t.Key(SDLK_F2, SDL_KMOD_LCTRL);   // a bookmark on the first line
  _At(ed, 2, 0);
  t.Key(SDLK_F2);                   // next bookmark: wraps around to it
  assert(!w.lsp_rename.open);
  assert(ed->cursor_a.line == 0);

  t.app->config.ApplyKeymapPreset("emacs");
  _At(ed, 0, 0);
  t.Key(SDLK_J, SDL_KMOD_LCTRL);
  assert(TestApp::Text(*ed) == "one\ntwo\nthree\n");

  t.app->config.ApplyKeymapPreset("standard");
  t.Key(SDLK_J, SDL_KMOD_LCTRL);
  assert(TestApp::Text(*ed) == "one two\nthree\n");
}
REGISTER_TEST(test_keymap_presets_in_the_editor);
