#include "test_common.hpp"
#include "TextEngine/Tabs.hpp"
#include "Basics/Utf8.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/Minimap.hpp"
#include <cmath>
#include <cassert>
#include <string>
#include <vector>

void test_tabs_visual_column()
{
  assert(TabsVisualColumn("abc", 2, 4) == 2);
  assert(TabsVisualColumn("\tx", 1, 4) == 4);
  assert(TabsVisualColumn("\t\tx", 2, 4) == 8);
  assert(TabsVisualColumn("ab\tx", 3, 4) == 4);    // a tab from column 2 moves 2
  assert(TabsVisualColumn("abcd\tx", 5, 4) == 8);  // a tab at a stop moves a full width
  assert(TabsVisualColumn("\xC3\xA9\tx", 2, 4) == 4);  // é is one column
  assert(TabsVisualColumn("\xFF\tx", 2, 4) == 4);  // so is a byte that isn't UTF-8
  assert(TabsVisualColumn("a\tb", 2, 8) == 8);
  assert(TabsVisualColumn("a\tb", 2, 1) == 2);     // width 1: a tab is one column
  assert(TabsVisualColumn("ab", 9, 4) == 2);       // past the end: the end
}
REGISTER_TEST(test_tabs_visual_column);

void test_tabs_column_at_visual()
{
  // "a\tb" at width 4 draws a in [0,1), the tab in [1,4), b in [4,5).
  assert(TabsColumnAtVisual("a\tb", 0, 4) == 0);
  assert(TabsColumnAtVisual("a\tb", 1, 4) == 1);
  assert(TabsColumnAtVisual("a\tb", 3, 4) == 1);
  assert(TabsColumnAtVisual("a\tb", 4, 4) == 2);
  assert(TabsColumnAtVisual("a\tb", 9, 4) == 3);   // past the end: the length

  // The inverse of TabsVisualColumn at every column, the end included.
  for (const char *line : {"\t\tx", "ab\tcd\t\te", "\xC3\xA9\t\xE2\x82\xAC", "\xFF\t\xFF"}) {
    I32 len = (I32)Utf8::Length(line);
    for (I32 tab_width : {1, 4, 8}) {
      for (I32 c = 0; c <= len; c++) {
        assert(TabsColumnAtVisual(line, TabsVisualColumn(line, c, tab_width), tab_width) == c);
      }
    }
  }
}
REGISTER_TEST(test_tabs_column_at_visual);

void test_tabs_expand()
{
  assert(TabsExpand("abc", 0, 4) == "abc");
  assert(TabsExpand("\tx", 0, 4) == "    x");
  assert(TabsExpand("ab\tx", 0, 4) == "ab  x");
  assert(TabsExpand("\tx", 2, 4) == "  x");        // a piece that starts at column 2
  assert(TabsExpand("\tx", 4, 4) == "    x");
  assert(TabsExpand("a\tb", 0, 1) == "a b");

  // Expanding a line in two pieces, the second from the visual column where
  // the first ends, gives the whole line's expansion: what lets the view
  // measure any range on its own.
  std::string line = "a\tbc\t\td";
  std::string whole = TabsExpand(line, 0, 4);
  assert(whole == "a   bc      d");
  for (I32 split = 0; split <= (I32)line.size(); split++) {
    std::string_view sv = line;
    std::string first = TabsExpand(sv.substr(0, split), 0, 4);
    std::string second = TabsExpand(sv.substr(split), TabsVisualColumn(line, split, 4), 4);
    assert(first + second == whole);
  }

  // Where each character starts in the result, plus the end.
  std::vector<UZ> starts;
  std::string shown = TabsExpand("a\t\xC3\xA9", 0, 4, &starts);
  assert(shown == "a   \xC3\xA9");
  assert((starts == std::vector<UZ>{0, 1, 4, 6}));
  TabsExpand("", 0, 4, &starts);
  assert((starts == std::vector<UZ>{0}));
}
REGISTER_TEST(test_tabs_expand);

// Every character's visual column in one pass, plus the line's end: what
// TabsVisualColumn gives one column at a time.
void test_tabs_visual_columns()
{
  for (const char *line : {"", "abc", "\t\tx", "ab\tcd\t\te", "\xC3\xA9\t\xE2\x82\xAC", "\xFF\t\xFF"}) {
    I32 len = (I32)Utf8::Length(line);
    for (I32 tab_width : {1, 4, 8}) {
      std::vector<I32> vcols = TabsVisualColumns(line, tab_width);
      assert((I32)vcols.size() == len + 1);
      for (I32 c = 0; c <= len; c++) {
        assert(vcols[c] == TabsVisualColumn(line, c, tab_width));
      }
    }
  }
}
REGISTER_TEST(test_tabs_visual_columns);

// A text view over `buf` with no fonts loaded: text measures 8 px per byte.
static auto _TabsView(Buffer &buf, HighlightScopes &hl, std::vector<TextLine> &lines,
                      bool wrap = false, F32 w = 800, MaxLineWidthCache *cache = nullptr) -> TextViewInfo
{
  return TextViewInfo {
    .font_id = "font.code", .scroll = 0, .scroll_x = 0, .view_box = {0, 0, w, 600},
    .buffer = buf, .cursor_a = {0, 0}, .cursor_b = {0, 0}, .is_focused = true,
    .word_wrap = wrap, .hl = hl, .lines = lines, .max_line_width_cache = cache,
  };
}

void test_tabs_text_view_positions()
{
  Buffer buf;
  buf.Insert({0, 0}, "\tx\nab\tx\nabcd\tx");
  HighlightScopes hl;
  std::vector<TextLine> lines;
  ResourcePack res;
  assert(res.tab_width == 4);
  TextViewInfo view = _TabsView(buf, hl, lines);

  auto x_of = [&](I32 l, I32 c) { return view.CursorRect(res, {l, c}).x - view.CursorRect(res, {l, 0}).x; };
  assert(x_of(0, 1) == 32);  // a tab from column 0: 4 columns, 8 px each
  assert(x_of(0, 2) == 40);
  assert(x_of(1, 3) == 32);  // "ab" and a 2-column tab
  assert(x_of(2, 5) == 64);  // a tab at a stop spans a full 4 columns
  res.tab_width = 8;
  assert(x_of(0, 1) == 64);
  res.tab_width = 4;

  // A click in the first half of the tab's span lands before it, in the
  // second half after it. Line 0 draws the tab over [0, 32) and x over [32, 40).
  Rect line0 = view.CursorRect(res, {0, 0});
  auto click = [&](F32 dx) { return view.Map(res, {line0.x + dx, line0.y + 1}).cursor; };
  assert(click(10).line == 0 && click(10).column == 0);
  assert(click(20).column == 1);
  assert(click(37).column == 2);
}
REGISTER_TEST(test_tabs_text_view_positions);

// The widest line is measured with its tabs expanded, and a cached width
// measured at another tab width isn't reused.
void test_tabs_max_line_width()
{
  Buffer buf;
  buf.Insert({0, 0}, "\tx\nabc");
  HighlightScopes hl;
  std::vector<TextLine> lines;
  ResourcePack res;
  MaxLineWidthCache cache;

  assert(_TabsView(buf, hl, lines, false, 800, &cache).MaxLineWidth(res) == 40);
  res.tab_width = 8;
  assert(_TabsView(buf, hl, lines, false, 800, &cache).MaxLineWidth(res) == 72);
  assert(_TabsView(buf, hl, lines).MaxLineWidth(res) == 72);
}
REGISTER_TEST(test_tabs_max_line_width);

// Wrapped, a tab on a continuation row still reaches the line's stops. The
// view is 192 px wide; the gutter takes 92 px (no font: 14 + 16 + 32 for
// "NNN\n" + 3 * 10 padding), leaving 100 px, 12.5 characters.
void test_tabs_wrapped_view()
{
  Buffer buf;
  buf.Insert({0, 0}, "aaaaaa aaaaaa\tc");
  HighlightScopes hl;
  std::vector<TextLine> lines;
  ResourcePack res;
  TextViewInfo view = _TabsView(buf, hl, lines, true, 192);

  // Row 0 is "aaaaaa " (columns 0-6), row 1 the rest from column 7 = visual
  // column 7. The tab at visual column 13 reaches 16: 3 columns. Counted
  // from the row's start instead it would reach 8 and span 2.
  Rect row0 = view.CursorRect(res, {0, 0});
  Rect before_c = view.CursorRect(res, {0, 14});
  assert(before_c.y > row0.y);
  assert(before_c.x == 92 + 72);  // "aaaaaa" + 3 spaces

  // Row 1 draws the tab over [48, 72): a click at 55 is before it, at 70 after.
  auto click = [&](F32 dx) { return view.Map(res, {92 + dx, before_c.y + 1}).cursor; };
  assert(click(55).column == 13);
  assert(click(70).column == 14);
}
REGISTER_TEST(test_tabs_wrapped_view);

// The minimap draws text at the columns it's drawn at in the editor: what
// follows a tab starts at the tab's stop (1.2 px per column, 2 px padding).
void test_tabs_minimap_columns()
{
  Buffer buf;
  buf.Insert({0, 0}, "\tx");
  HighlightScopes hl;
  std::vector<TextLine> lines(1);
  lines[0].segments = {{{{0, 0}, {0, 1}}, 0x112233FF}, {{{0, 1}, {0, 2}}, 0x445566FF}};
  std::vector<BufferRange> selections = {{{0, 1}, {0, 2}}};

  GfxBuffer out = {};
  GfxBuilder gfx = GfxBuilder::Begin(&out);
  DrawMinimap(gfx, {0, 0, 100, 100}, buf, lines, 0, 100, 100, hl, 4, nullptr, nullptr, &selections);

  auto rect_of = [&](Rgba color) -> Rect {
    for (const GfxCmd &c : out.commands) {
      if (c.type == GfxCmd::Type::RECT && c.color == color) return c.rect;
    }
    assert(!"no rect in that color");
    return {};
  };
  auto near = [](F32 a, F32 b) { return std::fabs(a - b) < 0.01f; };
  Rect tab = rect_of(0x112233B4);
  Rect x = rect_of(0x445566B4);
  Rect sel = rect_of(0x555555FF);
  assert(near(tab.x, 2) && near(tab.w, 4 * 1.2f));
  assert(near(x.x, 2 + 4 * 1.2f) && near(x.w, 1.2f));
  assert(near(sel.x, x.x) && near(sel.w, x.w));
}
REGISTER_TEST(test_tabs_minimap_columns);

// The Vim block cursor on a tab covers the tab's span, not one "W" (#244).
void test_tabs_block_cursor_width()
{
  Buffer buf;
  buf.Insert({0, 0}, "\tx\nab\tx");
  HighlightScopes hl;
  std::vector<TextLine> lines;
  ResourcePack res;
  TextViewInfo view = _TabsView(buf, hl, lines);
  view.is_block_cursor = true;

  assert(view.CursorRect(res, {0, 0}).w == 32);  // a 4-column tab
  assert(view.CursorRect(res, {0, 1}).w == 8);   // x
  assert(view.CursorRect(res, {1, 2}).w == 16);  // a tab from column 2
  assert(view.CursorRect(res, {1, 4}).w == 8);   // the line's end: one "W"
}
REGISTER_TEST(test_tabs_block_cursor_width);
