#include "test_common.hpp"
#include "UI/TextArea.hpp"
#include <cassert>
#include <string>

// Every character 10 wide (UTF-8 characters, not bytes).
static TextArea _TextArea(std::string_view text, F32 width)
{
  TextArea area;
  area.measure = [](std::string_view s) {
    F32 chars = 0;
    for (char c : s) chars += ((U8)c & 0xC0) != 0x80;
    return chars * 10;
  };
  area.SetText(text);
  area.Layout(width);
  return area;
}

void test_text_area_layout()
{
  // Hard breaks, soft wraps after spaces, and words split when they must.
  TextArea area = _TextArea("aaa bbb ccc\n\nabcdefghijkl", 80);
  assert(area.lines.size() == 5);
  assert(area.lines[0].start == 0 && area.lines[0].end == 8 && area.lines[0].soft);   // "aaa bbb "
  assert(area.lines[1].start == 8 && area.lines[1].end == 11 && !area.lines[1].soft); // "ccc"
  assert(area.lines[2].start == 12 && area.lines[2].end == 12);                       // empty line
  assert(area.lines[3].end - area.lines[3].start == 8 && area.lines[3].soft);         // "abcdefgh"
  assert(area.lines[4].end == area.buf.size());

  // The cursor's line: a wrap boundary belongs to the next line, a '\n' to its own.
  assert(area.LineOf(8) == 1);
  assert(area.LineOf(11) == 1);
  assert(area.LineOf(12) == 2);

  // Empty text is one empty line.
  area = _TextArea("", 80);
  assert(area.lines.size() == 1 && area.lines[0].start == 0 && area.lines[0].end == 0);
}

void test_text_area_editing()
{
  TextArea area = _TextArea("hello world", 200);

  // Typing replaces the selection; CRLF from the clipboard becomes LF.
  area.anchor = 6;
  area.cursor = 11;
  area.Insert("there\r\nfriend");
  assert(area.buf == "hello there\nfriend" && area.cursor == area.buf.size());

  // Word-wise movement and deletion.
  area.MoveLeft(true, false);
  assert(area.cursor == 12); // start of "friend"
  area.Backspace(true);
  assert(area.buf == "hello friend" && area.cursor == 6);
  area.Delete(true);
  assert(area.buf == "hello " && area.cursor == 6);

  // Backspace removes a whole UTF-8 character.
  area.SetText("a\xC3\xA9");
  area.Backspace(false);
  assert(area.buf == "a");

  // Shift-selection, and arrows collapse it to the side they point to.
  area.SetText("abcdef");
  area.cursor = 2;
  area.MoveRight(false, true);
  area.MoveRight(false, true);
  assert(area.SelectedText() == "cd");
  area.MoveLeft(false, false);
  assert(area.cursor == 2 && !area.HasSelection());
  area.SelectAll();
  assert(area.SelectedText() == "abcdef");
}

void test_text_area_vertical()
{
  // Up/Down keep the column (the x position), and report the edges.
  TextArea area = _TextArea("abcdef\nab\nabcdef", 200);
  area.cursor = 5; // line 0, column 5
  assert(!area.MoveVertical(-1, false));
  assert(area.MoveVertical(1, false));
  assert(area.cursor == 9); // end of the short line
  assert(area.MoveVertical(1, false));
  assert(area.cursor == 15); // back to column 5, not 2
  assert(!area.MoveVertical(1, false));

  // Home/End are per visual line; a wrapped line's End stops before the wrap.
  area = _TextArea("aaa bbb", 40); // "aaa " | "bbb"
  area.Layout(40);
  area.cursor = 1;
  area.MoveLineEnd(false);
  assert(area.cursor == 3);
  area.cursor = 5;
  area.MoveLineStart(false);
  assert(area.cursor == 4);
}

REGISTER_TEST(test_text_area_layout);
REGISTER_TEST(test_text_area_editing);
REGISTER_TEST(test_text_area_vertical);
