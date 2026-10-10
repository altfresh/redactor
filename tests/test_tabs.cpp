#include "test_common.hpp"
#include "TextEngine/Tabs.hpp"
#include "Basics/Utf8.hpp"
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
