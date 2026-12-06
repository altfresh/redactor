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

static SDL_Event _Key(SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE)
{
  SDL_Event e = {};
  e.type = SDL_EVENT_KEY_DOWN;
  e.key.key = key;
  e.key.mod = mod;
  return e;
}

static bool _Press(TextArea &area, SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE)
{
  SDL_Event e = _Key(key, mod);
  bool used = area.HandleEvent(e);
  area.Layout(200); // the owner lays out again every frame
  return used;
}

void test_text_area_multibyte_steps()
{
  // "aé€b" = 1 + 2 + 3 + 1 bytes: arrows and Delete never split a character.
  TextArea area = _TextArea("a\xC3\xA9\xE2\x82\xAC" "b", 200);
  area.cursor = 0;
  area.MoveRight(false, false); assert(area.cursor == 1);
  area.MoveRight(false, false); assert(area.cursor == 3);
  area.MoveRight(false, false); assert(area.cursor == 6);
  area.MoveLeft(false, false);  assert(area.cursor == 3);
  area.MoveLeft(false, true);
  assert(area.SelectedText() == "\xC3\xA9");
  area.MoveLeft(false, false); // collapses to the selection's left end
  assert(area.cursor == 1 && !area.HasSelection());
  area.Delete(false);
  assert(area.buf == "a\xE2\x82\xAC" "b" && area.cursor == 1);
}

void test_text_area_selection_either_direction()
{
  // A selection made leftwards deletes and copies the same as one made rightwards.
  TextArea area = _TextArea("hello world", 200);
  area.cursor = 5;
  area.anchor = 0;
  assert(area.SelectedText() == "hello");
  area.cursor = 0;
  area.anchor = 5;
  assert(area.SelectedText() == "hello");
  area.Backspace(false);
  assert(area.buf == " world" && area.cursor == 0 && !area.HasSelection());

  // An empty selection (anchor == cursor) is no selection: Backspace deletes a character.
  area.SetText("abc");
  area.anchor = 3;
  assert(!area.HasSelection());
  area.Backspace(false);
  assert(area.buf == "ab");
}

void test_text_area_vertical_across_wraps()
{
  // "ééé ééé" wraps at 40 into "ééé " | "ééé" (each é is 2 bytes, 10 wide).
  TextArea area = _TextArea("\xC3\xA9\xC3\xA9\xC3\xA9 \xC3\xA9\xC3\xA9\xC3\xA9", 40);
  assert(area.lines.size() == 2 && area.lines[0].soft);
  area.cursor = 4; // after the second é
  assert(area.MoveVertical(1, false));
  assert(area.cursor == 11); // after the second é of the next line, not mid-character
  assert(area.MoveVertical(-1, false));
  assert(area.cursor == 4);

  // Down from past the wrapped line's end lands at the end of a shorter line,
  // and Shift+Down selects what it passes over.
  area = _TextArea("abcdef\nab", 200);
  area.cursor = 4;
  assert(area.MoveVertical(1, true));
  assert(area.cursor == 9 && area.SelectedText() == "ef\nab");

  // A horizontal move forgets the remembered column.
  area = _TextArea("abcdef\nab\nabcdef", 200);
  area.cursor = 5;
  area.MoveVertical(1, false);  // to 9, the end of "ab"
  area.MoveLeft(false, false);  // column 1
  area.MoveVertical(1, false);
  assert(area.cursor == 11);    // column 1, not 5
}

void test_text_area_keys()
{
  TextArea area = _TextArea("one\ntwo", 200);

  // Unfocused, it uses nothing.
  SDL_Event e = _Key(SDLK_BACKSPACE);
  assert(!area.HandleEvent(e) && area.buf == "one\ntwo");
  area.focused = true;

  // Enter, Escape and Tab are the owner's; Shift+Enter is a line break.
  assert(!_Press(area, SDLK_RETURN));
  assert(!_Press(area, SDLK_ESCAPE));
  assert(!_Press(area, SDLK_TAB));
  assert(area.buf == "one\ntwo");
  assert(_Press(area, SDLK_RETURN, SDL_KMOD_LSHIFT));
  assert(area.buf == "one\ntwo\n" && area.cursor == 8);

  // Typed text goes in at the cursor.
  SDL_Event text = {};
  text.type = SDL_EVENT_TEXT_INPUT;
  text.text.text = "3";
  assert(area.HandleEvent(text));
  area.Layout(200);
  assert(area.buf == "one\ntwo\n3");

  // Down on the last line is the owner's (history); Shift+Down selects to the end.
  assert(!_Press(area, SDLK_DOWN));
  area.cursor = 5;
  assert(_Press(area, SDLK_DOWN, SDL_KMOD_LSHIFT));
  assert(_Press(area, SDLK_DOWN, SDL_KMOD_LSHIFT)); // past the last line: to the end
  assert(area.cursor == area.buf.size() && area.SelectedText() == "wo\n3");

  // Up on the first line is the owner's; Shift+Up selects to the start.
  area.anchor = TextArea::NO_ANCHOR;
  area.cursor = 2;
  assert(!_Press(area, SDLK_UP));
  assert(_Press(area, SDLK_UP, SDL_KMOD_LSHIFT));
  assert(area.cursor == 0 && area.SelectedText() == "on");

  // Ctrl+Home/End go to the ends of the text, Home/End to the line's.
  area.anchor = TextArea::NO_ANCHOR;
  area.cursor = 5;
  assert(_Press(area, SDLK_END));
  assert(area.cursor == 7);
  assert(_Press(area, SDLK_HOME));
  assert(area.cursor == 4);
  assert(_Press(area, SDLK_END, SDL_KMOD_LCTRL));
  assert(area.cursor == area.buf.size());
  assert(_Press(area, SDLK_HOME, (SDL_Keymod)(SDL_KMOD_LCTRL | SDL_KMOD_LSHIFT)));
  assert(area.cursor == 0 && area.SelectedText() == area.buf);

  // Ctrl+Backspace deletes a word.
  area.SetText("hello world");
  area.Layout(200);
  assert(_Press(area, SDLK_BACKSPACE, SDL_KMOD_LCTRL));
  assert(area.buf == "hello ");
}

REGISTER_TEST(test_text_area_layout);
REGISTER_TEST(test_text_area_editing);
REGISTER_TEST(test_text_area_vertical);
REGISTER_TEST(test_text_area_multibyte_steps);
REGISTER_TEST(test_text_area_selection_either_direction);
REGISTER_TEST(test_text_area_vertical_across_wraps);
REGISTER_TEST(test_text_area_keys);
