// Sticky scroll and breadcrumbs (#468): both show the chain of blocks the text
// is in. Sticky scroll pins the headers of the blocks the top of the view is
// inside; breadcrumbs show the file's path and the blocks around the cursor.
//
// Contract for the implementation (what these tests assume; none of it exists yet):
//
// Scopes (TextEngine/Editor.hpp; derived from fold_ranges, so no tree-sitter or LSP needed):
//   struct EditorScope { I32 header_line; I32 end_line; std::string label; };  // a block: header + inclusive range
//   auto Editor::ScopesAt(I32 line) const -> std::vector<EditorScope>;  // blocks with header_line <= line <= end_line, outermost first; [] for a line out of range
//   - one scope per header line: the widest fold range starting there (brace and indent detection both find most C++ blocks)
//   - label: the header line trimmed, minus a trailing "{" or ":" and the blanks before it ("struct Foo {" -> "struct Foo", "def bar(self):" -> "def bar(self)")
//   - kept up to date with the text (recomputed where fold_ranges is, on load and on every edit)
//
// Sticky scroll (drawn by Editor::DrawContent, over the text):
//   bool Editor::sticky_scroll = true;                       // the editor's switch
//   static constexpr int Editor::STICKY_SCROLL_MAX_LINES = 5;
//   struct StickyHit { I32 line; Rect rect; };               // a pinned header as drawn, window coordinates
//   std::vector<StickyHit> Editor::sticky_hits;              // filled by every draw, outermost first; empty when off
//   - with lh the line height, s = view.scroll and T = floor(s / lh) the top visible line (no folds, no wrap):
//     candidates = ScopesAt(T) with header_line < T, outermost first, at most STICKY_SCROLL_MAX_LINES (the outermost ones);
//     row i (0-based, end line E) is shown while (E + 1) * lh - s > i * lh, at y = text top + min(i * lh, E * lh - s)
//     (pushed up by its block's end; the first row that isn't shown ends the list)
//   - hit.rect: x = rect.x, w = the editor's width (gutter included), h = lh; each row an opaque background
//     rect exactly over hit.rect, then the header line's text (its line number may come before it)
//   - a left click on a pinned row: cursor (no selection) to the header's first non-blank column, scrolled so the
//     header line shows below the pinned rows
//
// Breadcrumbs (a bar along the top of the editor's rect, drawn by Editor::DrawContent):
//   bool Editor::show_breadcrumbs = true;
//   struct Breadcrumb { std::string label; I32 line; };      // line: -1 for a path segment, else the scope's header line
//   auto Editor::Breadcrumbs(std::string_view project_root) const -> std::vector<Breadcrumb>;
//     - the file's path relative to project_root, one segment per directory and the file name; just the file
//       name when the file isn't under project_root; nothing for a tab that isn't a file
//     - then ScopesAt(cursor_a.line), one crumb per scope, its label
//   static inline std::function<std::string(const Editor &)> Editor::project_root_for;  // the app sets it (the project folder)
//   struct BreadcrumbHit { Breadcrumb crumb; Rect rect; };
//   std::vector<BreadcrumbHit> Editor::breadcrumb_hits;      // filled by every draw, left to right; empty when off
//   - each crumb's label drawn inside its hit rect; separators between them are not hits
//   - while on, the text starts below the bar: LineRect, CursorAt, HitTestFoldColumn, KeepCursorInViewport and
//     sticky rows all measure from the bar's bottom; while off, the text has the whole rect again
//   - a left click on a scope crumb: cursor (no selection) to its header's first non-blank column, in view
//
// Settings and commands:
//   bool EditorConfig::sticky_scroll = true;   // [editor] sticky_scroll in redactor.toml (read and saved like minimap)
//   bool EditorConfig::breadcrumbs = true;     // [editor] breadcrumbs
//   Editor::apply_default_settings copies both onto every new editor (sticky_scroll, show_breadcrumbs)
//   command "editor.action.toggleStickyScroll" (View): flips the active editor's sticky_scroll
//   command "editor.action.toggleBreadcrumbs"  (View): flips the active editor's show_breadcrumbs
#include "test_app.hpp"
#include "Redactor/Config.hpp"

#include <algorithm>
#include <cmath>

namespace {

Editor *_Open(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.Frames(3);
  Editor *editor = t.ActiveEditor();
  editor->is_focused = true;  // keys go to it
  return editor;
}

// A draw command with its text copied out of the frame's buffer, in draw order.
struct Cmd
{
  GfxCmd cmd;
  std::string text;
};

std::vector<Cmd> _Draw(TestApp &t, Editor *ed)
{
  GfxBuffer buf = {};
  GfxBuilder gfx = GfxBuilder::Begin(&buf);
  ed->DrawContent(gfx, t.Window().res.pack);
  std::vector<Cmd> cmds;
  for (const GfxCmd &cmd : buf.commands) {
    Cmd c{cmd, std::string(cmd.text)};
    c.cmd.text = std::string_view();
    cmds.push_back(std::move(c));
  }
  return cmds;
}

bool _Near(F32 a, F32 b, F32 slack = 1.0f) { return a > b - slack && a < b + slack; }

// Both the view and where it's heading: DrawContent eases one toward the other.
void _ScrollTo(Editor *ed, F32 px)
{
  ed->view.scroll = px;
  ed->target_scroll = px;
}

void _At(Editor *ed, I32 line, I32 column)
{
  ed->cursor_a = ed->cursor_b = {line, column};
}

F32 _LineHeight(TestApp &t, Editor *ed)
{
  ResourcePack &res = t.Window().res.pack;
  F32 lh = ed->LineRect(res, 1).y - ed->LineRect(res, 0).y;
  assert(lh > 8);
  return lh;
}

// Where line 0 is drawn with the view at the top: where the text starts.
F32 _TextTop(TestApp &t, Editor *ed)
{
  _ScrollTo(ed, 0);
  _Draw(t, ed);
  return ed->LineRect(t.Window().res.pack, 0).y;
}

std::string _Squash(std::string_view s)
{
  std::string out;
  for (char c : s) if (c != ' ' && c != '\t') out += c;
  return out;
}

bool _EndsWith(const std::string &s, const std::string &tail)
{
  return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

// The text drawn inside `r` (by the middle of each piece), left to right,
// blanks dropped; only what was drawn after command `after`.
std::string _TextIn(const std::vector<Cmd> &cmds, Rect r, size_t after = 0)
{
  std::vector<const Cmd *> in;
  for (size_t i = after; i < cmds.size(); i++) {
    const GfxCmd &c = cmds[i].cmd;
    if (c.type != GfxCmd::Type::TEXT) continue;
    F32 cx = c.rect.x + c.rect.w / 2, cy = c.rect.y + c.rect.h / 2;
    if (cx >= r.x && cx < r.x + r.w && cy >= r.y && cy < r.y + r.h) in.push_back(&cmds[i]);
  }
  std::stable_sort(in.begin(), in.end(), [](const Cmd *a, const Cmd *b) { return a->cmd.rect.x < b->cmd.rect.x; });
  std::string out;
  for (const Cmd *c : in) out += c->text;
  return _Squash(out);
}

// The last opaque rect drawn exactly over `r` (a pinned row's background), or npos.
size_t _CoverIndex(const std::vector<Cmd> &cmds, Rect r)
{
  size_t found = std::string::npos;
  for (size_t i = 0; i < cmds.size(); i++) {
    const GfxCmd &c = cmds[i].cmd;
    if (c.type != GfxCmd::Type::RECT || (c.color & 0xFF) != 0xFF) continue;
    if (c.rect.x <= r.x + 1 && c.rect.x + c.rect.w >= r.x + r.w - 1 && _Near(c.rect.y, r.y) && _Near(c.rect.h, r.h)) found = i;
  }
  return found;
}

std::vector<I32> _StickyLines(const Editor *ed)
{
  std::vector<I32> lines;
  for (const StickyHit &hit : ed->sticky_hits) lines.push_back(hit.line);
  return lines;
}

std::vector<std::string> _Labels(const std::vector<EditorScope> &scopes)
{
  std::vector<std::string> labels;
  for (const EditorScope &s : scopes) labels.push_back(s.label);
  return labels;
}

std::vector<std::string> _Labels(const std::vector<Breadcrumb> &crumbs)
{
  std::vector<std::string> labels;
  for (const Breadcrumb &c : crumbs) labels.push_back(c.label);
  return labels;
}

std::vector<std::string> _HitLabels(const Editor *ed)
{
  std::vector<std::string> labels;
  for (const BreadcrumbHit &hit : ed->breadcrumb_hits) labels.push_back(hit.crumb.label);
  return labels;
}

const BreadcrumbHit *_Crumb(const Editor *ed, const std::string &label)
{
  for (const BreadcrumbHit &hit : ed->breadcrumb_hits) if (hit.crumb.label == label) return &hit;
  return nullptr;
}

const StickyHit *_Pinned(const Editor *ed, I32 line)
{
  for (const StickyHit &hit : ed->sticky_hits) if (hit.line == line) return &hit;
  return nullptr;
}

// Waits out the eased scroll after a jump.
void _Settle(TestApp &t, Editor *ed)
{
  assert(t.FramesUntil([&] { return std::fabs(ed->view.scroll - ed->target_scroll) < 0.5f; }));
  t.Frames(1);
}

// struct A (0..63) around void f() (1..32), then plenty to scroll through:
//   0 struct A {   1   void f() {   2..31 x();   32   }   33..62 int aN;   63 };   64.. filler
std::string _TwoLevels()
{
  std::string s = "struct A {\n  void f() {\n";
  for (int i = 0; i < 30; i++) s += "    x();\n";
  s += "  }\n";
  for (int i = 0; i < 30; i++) s += "  int a" + std::to_string(i) + ";\n";
  s += "};\n";
  for (int i = 0; i < 100; i++) s += "int filler" + std::to_string(i) + ";\n";
  return s;
}

// Six blocks deep at lines 6..45:
//   0 namespace ns {  1 struct Outer {  2 struct Inner {  3 void Run() {  4 if (ready) {  5 while (busy) {
//   6..45 step();  46 }  47 done();  48 }  49 after();  50 }  51 };  52 };  53 }  54.. filler
std::string _SixLevels()
{
  std::string s = "namespace ns {\nstruct Outer {\n  struct Inner {\n    void Run() {\n      if (ready) {\n        while (busy) {\n";
  for (int i = 0; i < 40; i++) s += "          step();\n";
  s += "        }\n        done();\n      }\n      after();\n    }\n  };\n};\n}\n";
  for (int i = 0; i < 100; i++) s += "int filler" + std::to_string(i) + ";\n";
  return s;
}

} // namespace

// Nested C++ blocks: every block a line is in, outermost first, each named by
// its header line. A header line is inside its own block; a block's closing
// line is still in it; a line past the end is in nothing.
void test_scopes_nested_cpp()
{
  TestApp t({{"main.cpp",
              "namespace ns {\n"        // 0
              "struct Foo {\n"          // 1
              "  int Bar(int x) {\n"    // 2
              "    if (x > 0) {\n"      // 3
              "      x++;\n"            // 4
              "      x--;\n"            // 5
              "    }\n"                 // 6
              "    return x;\n"         // 7
              "  }\n"                   // 8
              "  int y = 0;\n"          // 9
              "};\n"                    // 10
              "int Baz() {\n"           // 11
              "  return 2;\n"           // 12
              "}\n"                     // 13
              "}\n"}},                  // 14
            "main.cpp");
  Editor *ed = _Open(t);

  std::vector<EditorScope> deep = ed->ScopesAt(5);
  assert((_Labels(deep) == std::vector<std::string>{"namespace ns", "struct Foo", "int Bar(int x)", "if (x > 0)"}));
  // The widest range for each header: the braces', not the indentation's.
  assert(deep[0].header_line == 0 && deep[0].end_line == 14);
  assert(deep[1].header_line == 1 && deep[1].end_line == 10);
  assert(deep[2].header_line == 2 && deep[2].end_line == 8);
  assert(deep[3].header_line == 3 && deep[3].end_line == 6);

  assert((_Labels(ed->ScopesAt(9)) == std::vector<std::string>{"namespace ns", "struct Foo"}));
  assert((_Labels(ed->ScopesAt(12)) == std::vector<std::string>{"namespace ns", "int Baz()"}));
  assert((_Labels(ed->ScopesAt(2)) == std::vector<std::string>{"namespace ns", "struct Foo", "int Bar(int x)"}));
  assert((_Labels(ed->ScopesAt(6)) == std::vector<std::string>{"namespace ns", "struct Foo", "int Bar(int x)", "if (x > 0)"}));
  assert((_Labels(ed->ScopesAt(14)) == std::vector<std::string>{"namespace ns"}));
  assert(ed->ScopesAt(99).empty() && ed->ScopesAt(-1).empty());
}
REGISTER_TEST(test_scopes_nested_cpp);

// Python has no braces: its blocks come from indentation, and end at their
// last indented line. A blank line inside a class is in the class; one after
// it is in nothing.
void test_scopes_python_indentation()
{
  TestApp t({{"mod.py",
              "class Foo:\n"            // 0
              "    x = 1\n"             // 1
              "\n"                      // 2
              "    def bar(self):\n"    // 3
              "        a = 1\n"         // 4
              "        return a\n"      // 5
              "\n"                      // 6
              "    def baz(self):\n"    // 7
              "        pass\n"          // 8
              "        pass\n"          // 9
              "\n"                      // 10
              "def top():\n"            // 11
              "    y = 2\n"             // 12
              "    return y\n"}},       // 13
            "mod.py");
  Editor *ed = _Open(t);

  std::vector<EditorScope> in_bar = ed->ScopesAt(4);
  assert((_Labels(in_bar) == std::vector<std::string>{"class Foo", "def bar(self)"}));
  assert(in_bar[0].header_line == 0 && in_bar[0].end_line == 9);
  assert(in_bar[1].header_line == 3 && in_bar[1].end_line == 5);
  assert((_Labels(ed->ScopesAt(8)) == std::vector<std::string>{"class Foo", "def baz(self)"}));
  assert((_Labels(ed->ScopesAt(2)) == std::vector<std::string>{"class Foo"}));
  assert((_Labels(ed->ScopesAt(6)) == std::vector<std::string>{"class Foo"}));
  assert(ed->ScopesAt(10).empty());
  std::vector<EditorScope> in_top = ed->ScopesAt(12);
  assert((_Labels(in_top) == std::vector<std::string>{"def top()"}));
  assert(in_top[0].header_line == 11 && in_top[0].end_line == 13);
}
REGISTER_TEST(test_scopes_python_indentation);

// Prose has no blocks: no scopes, nothing pinned however far it's scrolled,
// and breadcrumbs with just the file's name.
void test_scopes_plain_text_has_none()
{
  std::string prose;
  for (int i = 0; i < 120; i++) prose += "Line " + std::to_string(i) + " of some notes.\n";
  TestApp t({{"notes.txt", prose}}, "notes.txt");
  Editor *ed = _Open(t);
  ed->show_breadcrumbs = false;
  for (I32 line : {0, 10, 60, 119}) assert(ed->ScopesAt(line).empty());

  F32 lh = _LineHeight(t, ed);
  _ScrollTo(ed, 40 * lh);
  _At(ed, 45, 0);
  _Draw(t, ed);
  assert(ed->sticky_hits.empty());
  assert((_Labels(ed->Breadcrumbs(t.workspace.string())) == std::vector<std::string>{"notes.txt"}));
}
REGISTER_TEST(test_scopes_plain_text_has_none);

// The scopes follow the text: a block typed in appears, lines added above it
// move it down.
void test_scopes_follow_edits()
{
  TestApp t({{"main.cpp", "int a;\nint b;\n"}}, "main.cpp");
  Editor *ed = _Open(t);
  assert(ed->ScopesAt(0).empty() && ed->ScopesAt(1).empty());

  ed->ReplaceLines(0, 2, "void g() {\n  int a;\n  int b;\n}\n");
  assert(t.FramesUntil([&] { return !ed->ScopesAt(1).empty(); }));
  std::vector<EditorScope> scopes = ed->ScopesAt(1);
  assert(scopes.size() == 1 && scopes[0].label == "void g()");
  assert(scopes[0].header_line == 0 && scopes[0].end_line == 3);

  ed->ReplaceLines(0, 0, "// c\n// d\n");
  assert(t.FramesUntil([&] { return !ed->ScopesAt(3).empty(); }));
  scopes = ed->ScopesAt(3);
  assert(scopes.size() == 1 && scopes[0].header_line == 2 && scopes[0].end_line == 5);
  assert(ed->ScopesAt(1).empty());
}
REGISTER_TEST(test_scopes_follow_edits);

// Scrolled into a block whose header went off the top, the header is pinned
// there, over the text, outermost first, one row each; scrolled back to the
// top, nothing is. With the setting off nothing is pinned anywhere. Drawn by
// the app's own frames too, not only when a test draws.
void test_sticky_scroll_pins_headers_scrolled_off()
{
  TestApp t({{"main.cpp", _TwoLevels()}}, "main.cpp");
  Editor *ed = _Open(t);
  ed->show_breadcrumbs = false;
  assert(ed->sticky_scroll);
  F32 lh = _LineHeight(t, ed);
  F32 top = _TextTop(t, ed);
  assert(ed->sticky_hits.empty());           // nothing is scrolled off yet

  _ScrollTo(ed, 20 * lh);
  _At(ed, 25, 4);
  std::vector<Cmd> cmds = _Draw(t, ed);
  assert((_StickyLines(ed) == std::vector<I32>{0, 1}));
  const char *headers[] = {"structA{", "voidf(){"};
  for (size_t i = 0; i < ed->sticky_hits.size(); i++) {
    Rect r = ed->sticky_hits[i].rect;
    assert(_Near(r.y, top + (F32)i * lh) && _Near(r.h, lh));
    assert(_Near(r.x, ed->rect.x) && r.w > ed->rect.w * 0.5f);
    size_t bg = _CoverIndex(cmds, r);
    assert(bg != std::string::npos);            // hides the line under it
    assert(_EndsWith(_TextIn(cmds, r, bg + 1), headers[i]));
  }

  // The app's frames draw them as well.
  t.Frames(1);
  assert((_StickyLines(ed) == std::vector<I32>{0, 1}));

  // Past f() only struct A is left; back at the top, nothing.
  _ScrollTo(ed, 40 * lh);
  _At(ed, 45, 2);
  _Draw(t, ed);
  assert((_StickyLines(ed) == std::vector<I32>{0}));
  _ScrollTo(ed, 0);
  _At(ed, 3, 0);
  _Draw(t, ed);
  assert(ed->sticky_hits.empty());

  // Off: nothing pinned, nothing drawn over the top rows.
  _ScrollTo(ed, 20 * lh);
  _At(ed, 25, 4);
  std::vector<Cmd> on = _Draw(t, ed);
  Rect first = ed->sticky_hits.at(0).rect;
  ed->sticky_scroll = false;
  std::vector<Cmd> off = _Draw(t, ed);
  assert(ed->sticky_hits.empty());
  assert(_CoverIndex(on, first) != std::string::npos && _CoverIndex(off, first) == std::string::npos);
}
REGISTER_TEST(test_sticky_scroll_pins_headers_scrolled_off);

// Six blocks deep, only the outermost STICKY_SCROLL_MAX_LINES (5) headers are
// pinned: more would eat the view.
void test_sticky_scroll_caps_at_max_lines()
{
  TestApp t({{"main.cpp", _SixLevels()}}, "main.cpp");
  Editor *ed = _Open(t);
  ed->show_breadcrumbs = false;
  assert(Editor::STICKY_SCROLL_MAX_LINES == 5);
  F32 lh = _LineHeight(t, ed);
  F32 top = _TextTop(t, ed);
  assert(ed->ScopesAt(20).size() == 6);

  _ScrollTo(ed, 20 * lh);
  _At(ed, 30, 10);
  _Draw(t, ed);
  assert((_StickyLines(ed) == std::vector<I32>{0, 1, 2, 3, 4}));
  for (size_t i = 0; i < ed->sticky_hits.size(); i++) assert(_Near(ed->sticky_hits[i].rect.y, top + (F32)i * lh));
}
REGISTER_TEST(test_sticky_scroll_caps_at_max_lines);

// As a block's last line comes up to its pinned header's row, the header
// slides up with it instead of covering the next block; once the last line is
// gone, so is the header. The outermost one goes the same way.
void test_sticky_scroll_pushes_up_at_scope_end()
{
  TestApp t({{"main.cpp", _TwoLevels()}}, "main.cpp");
  Editor *ed = _Open(t);
  ed->show_breadcrumbs = false;
  F32 lh = _LineHeight(t, ed);
  F32 top = _TextTop(t, ed);

  // f() ends at line 32: with half of line 31 scrolled off, f's row (row 1)
  // is half a line up, under struct A's row, which stays put.
  _ScrollTo(ed, 31.5f * lh);
  _At(ed, 40, 2);
  _Draw(t, ed);
  assert((_StickyLines(ed) == std::vector<I32>{0, 1}));
  assert(_Near(_Pinned(ed, 0)->rect.y, top));
  assert(_Near(_Pinned(ed, 1)->rect.y, top + 0.5f * lh));

  // Half of line 32 off: the rest of f() fits under struct A's row, so f's
  // header goes.
  _ScrollTo(ed, 32.5f * lh);
  _Draw(t, ed);
  assert((_StickyLines(ed) == std::vector<I32>{0}));
  assert(_Near(_Pinned(ed, 0)->rect.y, top));

  // struct A ends at 63: half of it off, its header half a line above the text.
  _ScrollTo(ed, 63.5f * lh);
  _At(ed, 70, 0);
  _Draw(t, ed);
  assert((_StickyLines(ed) == std::vector<I32>{0}));
  assert(_Near(_Pinned(ed, 0)->rect.y, top - 0.5f * lh));

  _ScrollTo(ed, 64 * lh);
  _Draw(t, ed);
  assert(ed->sticky_hits.empty());
}
REGISTER_TEST(test_sticky_scroll_pushes_up_at_scope_end);

// A click on a pinned header goes to it: the cursor to its first non-blank
// column, scrolled so the line is in view and not under the pinned rows.
void test_sticky_scroll_click_jumps_to_line()
{
  TestApp t({{"main.cpp", _TwoLevels()}}, "main.cpp");
  Editor *ed = _Open(t);
  ed->show_breadcrumbs = false;
  ResourcePack &res = t.Window().res.pack;
  F32 lh = _LineHeight(t, ed);
  F32 top = _TextTop(t, ed);

  _ScrollTo(ed, 20 * lh);
  _At(ed, 25, 4);
  t.Frames(1);
  const StickyHit *f = _Pinned(ed, 1);
  assert(f);
  Rect r = f->rect;
  t.Click(r.x + r.w / 2, r.y + r.h / 2);
  assert(ed->cursor_a.line == 1 && ed->cursor_a.column == 2);
  assert(ed->cursor_b.line == 1 && ed->cursor_b.column == 2);

  _Settle(t, ed);
  Rect line = ed->LineRect(res, 1);
  assert(line.y >= top - 0.5f && line.y + line.h <= ed->rect.y + ed->rect.h);
  for (const StickyHit &hit : ed->sticky_hits) assert(line.y >= hit.rect.y + hit.rect.h - 0.5f);
}
REGISTER_TEST(test_sticky_scroll_click_jumps_to_line);

// The path relative to the project, a segment per directory, then the blocks
// at the cursor. A file outside the project shows just its name; a tab that
// isn't a file has no path.
void test_breadcrumbs_path_and_scopes()
{
  TestApp t({{"src/app/main.cpp", _TwoLevels()}}, "src/app/main.cpp");
  Editor *ed = _Open(t);
  std::string root = t.workspace.string();

  _At(ed, 10, 4);
  std::vector<Breadcrumb> crumbs = ed->Breadcrumbs(root);
  assert((_Labels(crumbs) == std::vector<std::string>{"src", "app", "main.cpp", "struct A", "void f()"}));
  assert(crumbs[0].line == -1 && crumbs[1].line == -1 && crumbs[2].line == -1);
  assert(crumbs[3].line == 0 && crumbs[4].line == 1);

  assert((_Labels(ed->Breadcrumbs((t.workspace / "elsewhere").string())) ==
          std::vector<std::string>{"main.cpp", "struct A", "void f()"}));

  OpenEmptyFile(t.Window());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != ed; }));
  assert(t.ActiveEditor()->Breadcrumbs(root).empty());
}
REGISTER_TEST(test_breadcrumbs_path_and_scopes);

// The bar is drawn along the top of the editor, a hit per crumb left to
// right with its label in it, and the text starts below it: a click on a line
// still lands on that line. Off, the bar goes and the text moves up into its
// place. With sticky scroll too, the pinned rows start under the bar.
void test_breadcrumbs_drawn_above_text()
{
  TestApp t({{"src/main.cpp", _TwoLevels()}}, "src/main.cpp");
  Editor *ed = _Open(t);
  ResourcePack &res = t.Window().res.pack;
  assert(ed->show_breadcrumbs);
  F32 lh = _LineHeight(t, ed);

  _At(ed, 10, 4);
  F32 top_on = _TextTop(t, ed);
  std::vector<Cmd> cmds = _Draw(t, ed);
  assert((_HitLabels(ed) == std::vector<std::string>{"src", "main.cpp", "struct A", "void f()"}));
  F32 prev_right = ed->rect.x - 1;
  for (const BreadcrumbHit &hit : ed->breadcrumb_hits) {
    assert(hit.rect.x >= prev_right - 0.5f);
    prev_right = hit.rect.x + hit.rect.w;
    assert(hit.rect.y >= ed->rect.y - 0.5f && hit.rect.y + hit.rect.h <= top_on + 0.5f);
    assert(_TextIn(cmds, hit.rect) == _Squash(hit.crumb.label));
  }
  // A click on line 3 (by where it's drawn) still places the cursor on line 3.
  Rect line3 = ed->LineRect(res, 3);
  assert(ed->CursorAt(res, line3.x + 2, line3.y + line3.h / 2).line == 3);

  // Sticky rows go under the bar, not over it.
  _ScrollTo(ed, 20 * lh);
  _At(ed, 25, 4);
  _Draw(t, ed);
  assert(!ed->sticky_hits.empty() && _Near(ed->sticky_hits[0].rect.y, top_on));
  for (const BreadcrumbHit &hit : ed->breadcrumb_hits) assert(hit.rect.y + hit.rect.h <= ed->sticky_hits[0].rect.y + 0.5f);

  // Off: no bar, and the text takes its space back.
  ed->show_breadcrumbs = false;
  F32 top_off = _TextTop(t, ed);
  assert(ed->breadcrumb_hits.empty());
  assert(top_on - top_off > 8);
  assert(_Near(top_off, ed->rect.y, top_on - top_off - 1));
}
REGISTER_TEST(test_breadcrumbs_drawn_above_text);

// The crumbs follow the cursor as it moves, by the keyboard too.
void test_breadcrumbs_follow_cursor()
{
  TestApp t({{"main.cpp", _TwoLevels()}}, "main.cpp");
  Editor *ed = _Open(t);

  _At(ed, 10, 4);
  t.Frames(1);
  assert((_HitLabels(ed) == std::vector<std::string>{"main.cpp", "struct A", "void f()"}));
  _At(ed, 33, 2);
  t.Frames(1);
  assert((_HitLabels(ed) == std::vector<std::string>{"main.cpp", "struct A"}));
  t.Key(SDLK_UP);                             // onto f()'s closing line
  assert(ed->cursor_a.line == 32);
  assert((_HitLabels(ed) == std::vector<std::string>{"main.cpp", "struct A", "void f()"}));
  _At(ed, 80, 0);
  t.Frames(1);
  assert((_HitLabels(ed) == std::vector<std::string>{"main.cpp"}));
}
REGISTER_TEST(test_breadcrumbs_follow_cursor);

// A click on a block's crumb takes the cursor to that block's header (its
// first non-blank column), with nothing selected.
void test_breadcrumbs_click_moves_cursor()
{
  TestApp t({{"main.cpp", _TwoLevels()}}, "main.cpp");
  Editor *ed = _Open(t);
  ed->sticky_scroll = false;

  _At(ed, 20, 4);
  t.Frames(1);
  const BreadcrumbHit *a = _Crumb(ed, "struct A");
  assert(a && a->crumb.line == 0);
  Rect r = a->rect;
  t.Click(r.x + r.w / 2, r.y + r.h / 2);
  assert(ed->cursor_a.line == 0 && ed->cursor_a.column == 0);
  assert(ed->cursor_b.line == 0 && ed->cursor_b.column == 0);

  _At(ed, 20, 4);
  t.Frames(1);
  const BreadcrumbHit *f = _Crumb(ed, "void f()");
  assert(f && f->crumb.line == 1);
  r = f->rect;
  t.Click(r.x + r.w / 2, r.y + r.h / 2);
  assert(ed->cursor_a.line == 1 && ed->cursor_a.column == 2);
  assert(ed->cursor_b.line == 1 && ed->cursor_b.column == 2);
  _Settle(t, ed);
  ResourcePack &res = t.Window().res.pack;
  Rect line = ed->LineRect(res, 1);
  assert(line.y >= ed->rect.y && line.y + line.h <= ed->rect.y + ed->rect.h);
}
REGISTER_TEST(test_breadcrumbs_click_moves_cursor);

// Both are on by default; new editors take the [editor] settings, and the
// toggle commands flip them on the editor in front.
void test_sticky_scroll_and_breadcrumbs_settings_and_commands()
{
  TestApp t({{"a.cpp", "int a;\n"}, {"b.cpp", "int b;\n"}}, "a.cpp");
  Editor *a = _Open(t);
  assert(t.app->config.editor.sticky_scroll && t.app->config.editor.breadcrumbs);
  assert(a->sticky_scroll && a->show_breadcrumbs);

  assert(t.Command("editor.action.toggleStickyScroll"));
  assert(!a->sticky_scroll && a->show_breadcrumbs);
  assert(t.Command("editor.action.toggleBreadcrumbs"));
  assert(!a->sticky_scroll && !a->show_breadcrumbs);
  t.Frames(1);
  assert(a->breadcrumb_hits.empty());
  assert(t.Command("editor.action.toggleStickyScroll"));
  assert(t.Command("editor.action.toggleBreadcrumbs"));
  assert(a->sticky_scroll && a->show_breadcrumbs);
  t.Frames(1);
  assert(!a->breadcrumb_hits.empty());

  t.app->config.editor.sticky_scroll = false;
  t.app->config.editor.breadcrumbs = false;
  OpenFile(t.Window(), (t.workspace / "b.cpp").string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != a; }));
  Editor *b = t.ActiveEditor();
  assert(!b->sticky_scroll && !b->show_breadcrumbs);
  assert(a->sticky_scroll && a->show_breadcrumbs);   // a setting change leaves open tabs as the user set them
}
REGISTER_TEST(test_sticky_scroll_and_breadcrumbs_settings_and_commands);

// sticky_scroll and breadcrumbs under [editor] are read from redactor.toml,
// written only when they differ from the defaults, and read back.
void test_sticky_scroll_and_breadcrumbs_config_keys()
{
  Config defaults;
  assert(defaults.editor.sticky_scroll && defaults.editor.breadcrumbs);

  std::filesystem::path dir = TestTempDir("sticky_cfg");
  std::string hand = (dir / "hand.toml").string();
  std::ofstream(hand) << "[editor]\nsticky_scroll = false\nbreadcrumbs = false\n";
  Config read;
  std::optional<Config::Error> error = Config::LoadOver(read, hand);
  if (error) fprintf(stderr, "%s\n", error->c_str());
  assert(!error);
  assert(!read.editor.sticky_scroll && !read.editor.breadcrumbs);

  std::string saved = (dir / "saved.toml").string();
  assert(read.Save(saved));
  std::string text = TestApp::ReadFile(saved);
  assert(text.find("sticky_scroll = false") != std::string::npos);
  assert(text.find("breadcrumbs = false") != std::string::npos);
  Config back;
  assert(!Config::LoadOver(back, saved));
  assert(!back.editor.sticky_scroll && !back.editor.breadcrumbs);

  std::string plain = (dir / "plain.toml").string();
  assert(defaults.Save(plain));
  std::string plain_text = TestApp::ReadFile(plain);
  assert(plain_text.find("sticky_scroll") == std::string::npos && plain_text.find("breadcrumbs") == std::string::npos);
}
REGISTER_TEST(test_sticky_scroll_and_breadcrumbs_config_keys);
