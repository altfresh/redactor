// Line bookmarks: set per editor, carried along as lines are added and removed
// above them, stepped through with wraparound, listed across the open editors,
// marked in the gutter, and kept with the session (#468).
//
// Contract for the implementation
// --------------------------------
// Editor (src/TextEngine/Editor.hpp):
//   std::set<I32> bookmarks;           0-based lines with a bookmark, like folded_lines.
//   void ToggleBookmark(I32 line);      sets or clears `line`'s; a line outside the buffer is ignored.
//   void ClearBookmarks();              removes them all.
//   bool JumpToBookmark(bool forward);  cursor (no selection) to column 0 of the next/previous bookmarked
//                                       line after/before cursor_a's line, wrapping around; a folded block
//                                       hiding that line is unfolded; false (cursor unmoved) if none.
//   Edits move bookmarks with their line's text, in _EdPerformEdit (so typing, DeleteLines,
//   ReplaceLines, undo/redo and ReloadFromFile all follow):
//     insert of n line breaks at (L, c): bookmarks below L move down n; L's own moves too when c == 0.
//     removal (from, to): bookmarks below to.line move up by to.line - from.line; lines strictly
//       between are gone and lose theirs; from.line keeps its own unless the removal starts at its
//       column 0 and runs past its end; to.line's moves to from.line (its tail joins it) unless none of
//       its text is left (to.column > 0 and at its end). Two landing on one line make one.
//     DeleteLines on the last line keeps the bookmark of the line before it (today it goes through
//       ReplaceLines(first-1, last+1, kept), which would remove and re-insert that line).
// TextViewInfo (src/TextEngine/TextEngine.hpp):
//   const std::set<I32> *bookmarks = nullptr;   set by _EdGetViewInfo.
//   Draws a mark (filled rects, not a glyph) on each bookmarked line, inside the gutter's left
//   columns [view_box.x, view_box.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W] and within the line's
//   row, in a color other than the breakpoint's 0xF7768EFF, with and without word wrap. A
//   breakpoint on the same line is still drawn. Suggested theme key: "editor.bookmark".
// Commands (src/Redactor/RegisterEditorCommands.cpp, category "Editor", when _EditorHasKeys):
//   editor.action.toggleBookmark    "Toggle Bookmark"       Ctrl+F2        cursor_a's line.
//   editor.action.nextBookmark      "Next Bookmark"         Ctrl+K Ctrl+N  JumpToBookmark(true).
//   editor.action.previousBookmark  "Previous Bookmark"     Ctrl+K Ctrl+P  JumpToBookmark(false).
//   editor.action.clearBookmarks    "Clear Bookmarks"       (none)         ClearBookmarks().
//   F2 stays editor.action.rename (VS Code's key, and test_app_editor_commands_function_keys_with_
//   find_focused pins it), so next/previous take Visual Studio's bookmark chords instead of F2/Shift+F2.
// Command (no `when` gate; returns false and opens nothing when no open editor has a bookmark):
//   editor.action.goToBookmark      "Go to Bookmark..."     (none)
//   Opens window.plugin_quick_pick with one item per bookmark of every open file editor, in
//   editor_controller.editors order then by line: label "<path relative to the project root>:<1-based
//   line>", description the line's text without its leading whitespace. Choosing one shows that
//   editor's tab and puts its cursor at {line, 0}.
// Sessions (src/Redactor/SessionStorage.*, RedactorWindow_Session.cpp):
//   Sessions::EditorState::bookmarks    std::vector<int>, 0-based, ascending.
//   JSON key "bookmarks" (array of numbers) per editor; absent in old sessions: none.
//   CaptureSession fills it from Editor::bookmarks; RestoreSession sets Editor::bookmarks from it,
//   dropping lines past the end of the file as it is now.
#include "test_app.hpp"
#include "Redactor/SessionStorage.hpp"
#include "TextEngine/FoldDetector.hpp"
#include "TextEngine/TextEngine.hpp"

#include <algorithm>
#include <set>

namespace {

// An editor with no app around it: enough for the bookmarks' bookkeeping.
struct Plain
{
  LspService lsp;
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed;

  explicit Plain(std::string_view text) : lsp({}), ed(lsp, hl, res, registry)
  {
    ed.buffer.Insert({0, 0}, text);
  }
};

void _At(Editor &ed, I32 line, I32 column) { ed.cursor_a = ed.cursor_b = {line, column}; }

bool _Marks(const Editor &ed, std::set<I32> lines) { return ed.bookmarks == lines; }

std::string _Line(const Editor &ed, I32 line) { return ed.buffer.lines[line].data; }

Editor *_Open(TestApp &t)
{
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  t.Frames(3);
  return t.ActiveEditor();
}

Editor *_OpenOther(TestApp &t, const std::string &rel)
{
  Editor *before = t.ActiveEditor();
  OpenFile(t.Window(), (t.workspace / rel).string());
  assert(t.FramesUntil([&] { return t.ActiveEditor() && t.ActiveEditor() != before; }));
  t.Frames(2);
  return t.ActiveEditor();
}

std::vector<GfxCmd> _Rects(TestApp &t, Editor *ed)
{
  GfxBuffer buf = {};
  GfxBuilder gfx = GfxBuilder::Begin(&buf);
  ed->DrawContent(gfx, t.Window().res.pack);
  std::vector<GfxCmd> rects;
  for (GfxCmd cmd : buf.commands) {
    if (cmd.type != GfxCmd::Type::RECT) continue;
    cmd.text = std::string_view();  // lives in the buffer
    rects.push_back(cmd);
  }
  return rects;
}

// The rects in `with` that `without` has none like. Colors are compared without
// their alpha: the focused cursor pulses (its alpha follows the clock), so it
// can differ between two draws on a slow machine without anything being added.
std::vector<GfxCmd> _Added(const std::vector<GfxCmd> &without, const std::vector<GfxCmd> &with)
{
  std::vector<GfxCmd> pool = without, added;
  for (const GfxCmd &cmd : with) {
    auto same = [&](const GfxCmd &o) {
      return (o.color | 0xFF) == (cmd.color | 0xFF) && o.rect.x == cmd.rect.x && o.rect.y == cmd.rect.y && o.rect.w == cmd.rect.w && o.rect.h == cmd.rect.h;
    };
    auto it = std::find_if(pool.begin(), pool.end(), same);
    if (it != pool.end()) pool.erase(it);
    else added.push_back(cmd);
  }
  return added;
}

// In the gutter's left columns (breakpoint and fold) and in the row of `row`.
bool _InGutterRow(const Editor &ed, const GfxCmd &mark, Rect row)
{
  F32 left = ed.rect.x, right = ed.rect.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W;
  return mark.rect.w > 0 && mark.rect.h > 0 &&
         mark.rect.x >= left - 0.5f && mark.rect.x + mark.rect.w <= right + 0.5f &&
         mark.rect.y >= row.y - 0.5f && mark.rect.y + mark.rect.h <= row.y + row.h + 0.5f;
}

} // namespace

// A bookmark is a toggle on a line; clearing takes them all. Lines past the
// end can't have one: there's nothing there to come back to.
void test_bookmarks_toggle_and_clear()
{
  Plain p("one\ntwo\nthree\n");
  Editor &ed = p.ed;
  assert(ed.bookmarks.empty());
  ed.ToggleBookmark(1);
  ed.ToggleBookmark(3);  // the empty last line is a line
  assert(_Marks(ed, {1, 3}));
  ed.ToggleBookmark(1);
  assert(_Marks(ed, {3}));
  ed.ToggleBookmark(4);
  ed.ToggleBookmark(-1);
  assert(_Marks(ed, {3}));
  ed.ToggleBookmark(0);
  ed.ClearBookmarks();
  assert(ed.bookmarks.empty());
  assert(TestApp::Text(ed) == "one\ntwo\nthree\n");  // bookmarks never touch the text
}
REGISTER_TEST(test_bookmarks_toggle_and_clear);

// A bookmark stays with its line's text: lines added or removed above move
// it, a break typed at the end of its line leaves it, one typed at its start
// pushes the text (and the bookmark) down. Undo moves it back.
void test_bookmarks_follow_inserted_and_removed_lines()
{
  Plain p("a\nb\nc\nd\n");
  Editor &ed = p.ed;
  ed.ToggleBookmark(1);  // b
  ed.ToggleBookmark(3);  // d

  _At(ed, 0, 0);
  ed.Insert("x\ny\n");
  assert(_Marks(ed, {3, 5}) && _Line(ed, 3) == "b" && _Line(ed, 5) == "d");
  ed.Undo();
  assert(TestApp::Text(ed) == "a\nb\nc\nd\n");
  assert(_Marks(ed, {1, 3}));

  _At(ed, 0, 0);
  ed.DeleteLines();  // a
  assert(TestApp::Text(ed) == "b\nc\nd\n");
  assert(_Marks(ed, {0, 2}));

  _At(ed, 0, 1);
  ed.Insert("\n");  // after b
  assert(_Marks(ed, {0, 3}) && _Line(ed, 0) == "b" && _Line(ed, 3) == "d");
  _At(ed, 3, 0);
  ed.Insert("\n");  // before d
  assert(_Marks(ed, {0, 4}) && _Line(ed, 4) == "d");

  _At(ed, 0, 0);
  ed.Insert("zz");  // typing in a line moves nothing
  assert(_Marks(ed, {0, 4}));
}
REGISTER_TEST(test_bookmarks_follow_inserted_and_removed_lines);

// A line deleted whole loses its bookmark; a line joined onto the one above
// (Backspace at its start, a selection ending inside it) takes its bookmark
// there. Deleting the last line keeps the bookmark of the line before it.
void test_bookmarks_on_deleted_and_joined_lines()
{
  Plain p("a\nb\nc\nd\ne");
  Editor &ed = p.ed;
  for (I32 l : {1, 2, 4}) ed.ToggleBookmark(l);

  _At(ed, 1, 0);
  ed.DeleteLines();  // b, bookmarked
  assert(TestApp::Text(ed) == "a\nc\nd\ne");
  assert(_Marks(ed, {1, 3}));

  _At(ed, 1, 0);
  ed.Remove();  // Backspace: c joins a
  assert(TestApp::Text(ed) == "ac\nd\ne");
  assert(_Marks(ed, {0, 2}));

  // The last line: its bookmark goes, the line before keeps its own (or
  // gets none).
  ed.ClearBookmarks();
  ed.ToggleBookmark(1);  // d
  _At(ed, 2, 0);
  ed.DeleteLines();      // e
  assert(TestApp::Text(ed) == "ac\nd");
  assert(_Marks(ed, {1}));
  ed.Undo();
  assert(TestApp::Text(ed) == "ac\nd\ne");
  ed.ClearBookmarks();
  ed.ToggleBookmark(2);  // e
  _At(ed, 2, 0);
  ed.DeleteLines();
  assert(TestApp::Text(ed) == "ac\nd");
  assert(ed.bookmarks.empty());

  // A selection across lines: the first keeps its own (its start is left),
  // the ones in between go, the last one's tail joins the first.
  ed.ReplaceLines(0, (I32)ed.buffer.lines.size(), "a1\nb2\nc3\nd4");
  ed.ClearBookmarks();
  for (I32 l : {1, 2, 3}) ed.ToggleBookmark(l);
  ed.cursor_b = {0, 1};
  ed.cursor_a = {2, 1};
  ed.Remove();
  assert(TestApp::Text(ed) == "a3\nd4");
  assert(_Marks(ed, {0, 1}));
  // From a line's start: that line goes whole.
  ed.ReplaceLines(0, (I32)ed.buffer.lines.size(), "a1\nb2\nc3\nd4");
  ed.ClearBookmarks();
  ed.ToggleBookmark(0);
  ed.ToggleBookmark(2);
  ed.cursor_b = {0, 0};
  ed.cursor_a = {2, 0};
  ed.Remove();
  assert(TestApp::Text(ed) == "c3\nd4");
  assert(_Marks(ed, {0}) && _Line(ed, 0) == "c3");
}
REGISTER_TEST(test_bookmarks_on_deleted_and_joined_lines);

// A file another program changed comes back as an edit of the lines that
// differ: lines written above a bookmark move it, as typing them would.
void test_bookmarks_follow_a_reload_from_disk()
{
  std::filesystem::path file = TestTempDir("bookmarks") / "notes.txt";
  std::ofstream(file, std::ios::binary) << "one\ntwo\nthree\n";
  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry, file.string());
  ed.ToggleBookmark(1);  // two
  std::ofstream(file, std::ios::binary | std::ios::trunc) << "zero\nhalf\none\ntwo\nthree\n";
  assert(ed.ReloadFromFile());
  assert(TestApp::Text(ed) == "zero\nhalf\none\ntwo\nthree\n");
  assert(_Marks(ed, {3}) && _Line(ed, 3) == "two");
  // A line changed below it leaves it be.
  std::ofstream(file, std::ios::binary | std::ios::trunc) << "zero\nhalf\none\ntwo\nTHREE\n";
  assert(ed.ReloadFromFile());
  assert(_Marks(ed, {3}));
}
REGISTER_TEST(test_bookmarks_follow_a_reload_from_disk);

// Next and previous step from the cursor's line to the nearest bookmark on
// that side, wrapping past the ends, to the line's start; with none they do
// nothing. A bookmark inside a folded block opens it: the cursor is never
// left on a hidden line.
void test_bookmarks_jump_wraps_around()
{
  Plain p("void f() {\n  a;\n  b;\n}\nx\ny\n");
  Editor &ed = p.ed;
  _At(ed, 0, 3);
  assert(!ed.JumpToBookmark(true) && !ed.JumpToBookmark(false));
  assert(ed.cursor_a.line == 0 && ed.cursor_a.column == 3);

  ed.ToggleBookmark(2);
  ed.ToggleBookmark(4);
  _At(ed, 2, 2);  // on a bookmark: the next one is past it
  assert(ed.JumpToBookmark(true));
  assert(ed.cursor_a.line == 4 && ed.cursor_a.column == 0);
  assert(ed.cursor_b.line == 4 && ed.cursor_b.column == 0);
  assert(ed.JumpToBookmark(true));   // past the last: the first
  assert(ed.cursor_a.line == 2);
  assert(ed.JumpToBookmark(false));  // before the first: the last
  assert(ed.cursor_a.line == 4);
  _At(ed, 5, 0);
  assert(ed.JumpToBookmark(false) && ed.cursor_a.line == 4);
  _At(ed, 3, 0);
  assert(ed.JumpToBookmark(false) && ed.cursor_a.line == 2);

  // A lone bookmark is its own next and previous.
  ed.ToggleBookmark(4);
  _At(ed, 2, 1);
  assert(ed.JumpToBookmark(true) && ed.cursor_a.line == 2 && ed.cursor_a.column == 0);

  // Inside a folded block.
  ed.fold_ranges = DetectFoldRanges(ed.buffer);
  assert(!ed.fold_ranges.empty() && ed.fold_ranges[0].start_line == 0);
  ed.folded_lines = {0};
  _At(ed, 4, 0);
  assert(ed.JumpToBookmark(true) && ed.cursor_a.line == 2);
  assert(ed.folded_lines.empty());
}
REGISTER_TEST(test_bookmarks_jump_wraps_around);

// The commands and their keys, in the app: Ctrl+F2 toggles the cursor's line,
// Ctrl+K Ctrl+N / Ctrl+K Ctrl+P step through them, Clear Bookmarks drops them.
// F2 is still Rename.
void test_bookmarks_commands_and_keys()
{
  TestApp t({{"a.txt", "l0\nl1\nl2\nl3\nl4\nl5\n"}}, "a.txt");
  Editor *ed = _Open(t);

  _At(*ed, 1, 1);
  t.Key(SDLK_F2, SDL_KMOD_CTRL);
  assert(_Marks(*ed, {1}));
  _At(*ed, 4, 0);
  assert(t.Command("editor.action.toggleBookmark"));
  assert(_Marks(*ed, {1, 4}));
  assert(TestApp::Text(*ed) == "l0\nl1\nl2\nl3\nl4\nl5\n");

  _At(*ed, 0, 0);
  t.Key(SDLK_K, SDL_KMOD_CTRL);
  t.Key(SDLK_N, SDL_KMOD_CTRL);
  assert(ed->cursor_a.line == 1);
  t.Key(SDLK_K, SDL_KMOD_CTRL);
  t.Key(SDLK_N, SDL_KMOD_CTRL);
  assert(ed->cursor_a.line == 4);
  assert(t.Command("editor.action.nextBookmark"));
  assert(ed->cursor_a.line == 1);  // wrapped
  t.Key(SDLK_K, SDL_KMOD_CTRL);
  t.Key(SDLK_P, SDL_KMOD_CTRL);
  assert(ed->cursor_a.line == 4);  // wrapped back
  assert(t.Command("editor.action.previousBookmark"));
  assert(ed->cursor_a.line == 1);
  assert(t.ActiveEditor() == ed);  // no new file from the Ctrl+N

  // Ctrl+F2 again on a bookmarked line takes it off.
  t.Key(SDLK_F2, SDL_KMOD_CTRL);
  assert(_Marks(*ed, {4}));

  assert(t.Command("editor.action.clearBookmarks"));
  assert(ed->bookmarks.empty());

  // F2 alone is Rename, not a bookmark step.
  ed->ToggleBookmark(4);
  _At(*ed, 0, 0);
  t.Key(SDLK_F2);
  t.Frames(2);
  assert(t.Window().lsp_rename.open);
  assert(ed->cursor_a.line == 0 && _Marks(*ed, {4}));
}
REGISTER_TEST(test_bookmarks_commands_and_keys);

// Go to Bookmark lists every bookmark of the open files, as file:line and the
// line's text, and picking one shows that file at that line. With none
// anywhere there is nothing to pick from.
void test_bookmarks_go_to_bookmark_picker()
{
  TestApp t({{"a.txt", "one\ntwo\nthree\n"}, {"sub/b.txt", "four\n    five\nsix\n"}}, "a.txt");
  Editor *a = _Open(t);
  RedactorWindow &w = t.Window();
  assert(!t.Command("editor.action.goToBookmark"));
  assert(!w.plugin_quick_pick.open);

  a->ToggleBookmark(2);
  a->ToggleBookmark(0);
  Editor *b = _OpenOther(t, "sub/b.txt");
  b->ToggleBookmark(1);

  assert(t.Command("editor.action.goToBookmark"));
  t.Frames(2);
  auto &pick = w.plugin_quick_pick;
  assert(pick.open && pick.items.size() == 3);
  assert(pick.items[0].label == "a.txt:1" && pick.items[0].description == "one");
  assert(pick.items[1].label == "a.txt:3" && pick.items[1].description == "three");
  assert(pick.items[2].label == "sub/b.txt:2" && pick.items[2].description == "five");

  t.Type("three");
  t.Frames(2);
  assert(pick.item_count == 1);
  t.Key(SDLK_RETURN);
  assert(t.FramesUntil([&] { return t.ActiveEditor() == a; }));
  assert(a->cursor_a.line == 2 && a->cursor_a.column == 0);
  assert(!pick.open);
}
REGISTER_TEST(test_bookmarks_go_to_bookmark_picker);

// The gutter marks a bookmarked line, left of the line numbers and in that
// line's row, wrapped or not; a breakpoint on the same line still shows, and
// the two don't look alike.
void test_bookmarks_gutter_mark()
{
  TestApp t({{"a.txt", "one\ntwo\nthree\n"}}, "a.txt");
  Editor *ed = _Open(t);
  ResourcePack &res = t.Window().res.pack;

  std::vector<GfxCmd> plain = _Rects(t, ed);
  ed->ToggleBookmark(1);
  std::vector<GfxCmd> marks = _Added(plain, _Rects(t, ed));
  assert(!marks.empty());
  Rect row = ed->LineRect(res, 1);
  for (const GfxCmd &m : marks) assert(_InGutterRow(*ed, m, row));

  // With a breakpoint there (1-based).
  ed->ClearBookmarks();
  ed->breakpoints = {2};
  std::vector<GfxCmd> bp_only = _Rects(t, ed);
  ed->ToggleBookmark(1);
  std::vector<GfxCmd> both = _Rects(t, ed);
  std::vector<GfxCmd> added = _Added(bp_only, both);
  assert(!added.empty());
  for (const GfxCmd &m : added) assert(m.color != 0xF7768EFF && _InGutterRow(*ed, m, row));
  assert(std::any_of(both.begin(), both.end(), [](const GfxCmd &c) { return c.color == 0xF7768EFF; }));
  ed->breakpoints.clear();

  // Wrapped text: on the row its line starts.
  ed->word_wrap = true;
  ed->ClearBookmarks();
  std::vector<GfxCmd> wrapped = _Rects(t, ed);
  ed->ToggleBookmark(2);
  std::vector<GfxCmd> wrapped_marks = _Added(wrapped, _Rects(t, ed));
  assert(!wrapped_marks.empty());
  Rect row2 = ed->LineRect(res, 2);
  for (const GfxCmd &m : wrapped_marks) assert(_InGutterRow(*ed, m, row2));

  ed->ClearBookmarks();
  assert(_Added(wrapped, _Rects(t, ed)).empty());
}
REGISTER_TEST(test_bookmarks_gutter_mark);

// Sessions keep each editor's bookmarks: written to the JSON and read back; a
// session saved before bookmarks existed has none.
void test_bookmarks_session_json()
{
  Sessions::SessionData s;
  s.id = "s-1";
  s.name = "with bookmarks";
  s.workspace_path = "/ws";
  Sessions::EditorState with;
  with.filepath = "/ws/a.txt";
  with.bookmarks = {0, 7, 12};
  Sessions::EditorState without;
  without.filepath = "/ws/b.txt";
  s.editors = {with, without};

  std::string json = Sessions::SessionStorage::SerializeToJson(s);
  assert(json.find("\"bookmarks\"") != std::string::npos);
  auto back = Sessions::SessionStorage::DeserializeFromJson(json);
  assert(back && back->editors.size() == 2);
  assert(back->editors[0].bookmarks == std::vector<int>({0, 7, 12}));
  assert(back->editors[1].bookmarks.empty());

  // An old session, from before: no key at all.
  std::string old = "{\"id\":\"s-0\",\"name\":\"old\",\"workspace_path\":\"/ws\","
                    "\"editors\":[{\"filepath\":\"/ws/a.txt\",\"cursor_line\":3,\"cursor_col\":0}]}";
  auto old_back = Sessions::SessionStorage::DeserializeFromJson(old);
  assert(old_back && old_back->editors.size() == 1);
  assert(old_back->editors[0].cursor_line == 3 && old_back->editors[0].bookmarks.empty());
}
REGISTER_TEST(test_bookmarks_session_json);

// Bookmarks survive closing the file and coming back through the session, as
// after a restart: the reopened editor is a new one and has them from the
// saved session, less any line the file no longer has.
void test_bookmarks_saved_and_restored_with_the_session()
{
  TestApp t({{"a.txt", "one\ntwo\nthree\nfour\nfive\n"}}, "a.txt");
  Editor *ed = _Open(t);
  RedactorWindow &w = t.Window();
  const std::string path = (t.workspace / "a.txt").string();
  ed->ToggleBookmark(3);
  ed->ToggleBookmark(1);

  Sessions::SessionData captured = CaptureSession(w);
  assert(captured.editors.size() == 1 && captured.editors[0].filepath == path);
  assert(captured.editors[0].bookmarks == std::vector<int>({1, 3}));

  assert(t.Command("workbench.action.saveSession"));
  assert(t.Command("workbench.action.closeTab"));
  assert(t.FramesUntil([&] {
    for (const auto &e : t.app->editor_controller.editors) {
      if (e && e->file_target.filename == path) return false;
    }
    return true;
  }));

  // Shorter while closed: line 3 is gone, line 1 still there.
  std::ofstream(t.workspace / "a.txt", std::ios::binary | std::ios::trunc) << "one\ntwo\n";
  assert(t.Command("workbench.action.restoreLatestSession"));
  assert(t.FramesUntil([&] { return w.GetEditor() && w.GetEditor()->file_target.filename == path; }));
  assert(_Marks(*w.GetEditor(), {1}));

  // And from a session that was never this window's: RestoreSession opens the
  // file with the bookmarks it lists.
  assert(t.Command("workbench.action.closeTab"));
  Sessions::SessionData other = captured;
  other.editors[0].bookmarks = {0, 2};
  RestoreSession(w, other);
  assert(t.FramesUntil([&] { return w.GetEditor() && w.GetEditor()->file_target.filename == path; }));
  assert(_Marks(*w.GetEditor(), {0, 2}));  // "one\ntwo\n": line 2 is the empty last one
}
REGISTER_TEST(test_bookmarks_saved_and_restored_with_the_session);
