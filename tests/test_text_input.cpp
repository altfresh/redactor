#include "test_common.hpp"
#include "UI/TextInput.hpp"
#include <cassert>
#include <cstring>
#include "Basics/Clipboard.hpp"
#include <cstdio>

static SDL_Event Key(SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE)
{
  SDL_Event e = {};
  e.type = SDL_EVENT_KEY_DOWN;
  e.key.key = key;
  e.key.mod = mod;
  return e;
}

static SDL_Event Text(const char *text)
{
  SDL_Event e = {};
  e.type = SDL_EVENT_TEXT_INPUT;
  e.text.text = text;
  return e;
}

static TextInput Focused(const char *buf, size_t cursor)
{
  TextInput in;
  in.buf = buf;
  in.cursor = cursor;
  in.focused = true;
  return in;
}

static void Press(TextInput &in, SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE)
{
  SDL_Event e = Key(key, mod);
  assert(in.HandleEvent(e));
}

void test_text_input_ignores_events_unfocused()
{
  TextInput in;
  in.buf = "abc";
  SDL_Event e = Text("x");
  assert(!in.HandleEvent(e));
  assert(in.buf == "abc");
}

void test_text_input_steps_over_multibyte_glyphs()
{
  // "ač€😀" = 1 + 2 + 3 + 4 bytes.
  TextInput in = Focused("a\xC4\x8D\xE2\x82\xAC\xF0\x9F\x98\x80", 10);
  Press(in, SDLK_LEFT);  assert(in.cursor == 6);
  Press(in, SDLK_LEFT);  assert(in.cursor == 3);
  Press(in, SDLK_LEFT);  assert(in.cursor == 1);
  Press(in, SDLK_RIGHT); assert(in.cursor == 3);
  Press(in, SDLK_BACKSPACE);
  assert(in.buf == "a\xE2\x82\xAC\xF0\x9F\x98\x80" && in.cursor == 1);
  Press(in, SDLK_DELETE);
  assert(in.buf == "a\xF0\x9F\x98\x80" && in.cursor == 1);
}

void test_text_input_shift_selects_and_typing_replaces()
{
  TextInput in = Focused("hello", 5);
  Press(in, SDLK_LEFT, SDL_KMOD_LSHIFT);
  Press(in, SDLK_LEFT, SDL_KMOD_LSHIFT);
  assert(in.HasSelection() && in.sel_start == 5 && in.cursor == 3);
  SDL_Event e = Text("p!");
  assert(in.HandleEvent(e));
  assert(in.buf == "help!" && in.cursor == 5 && !in.HasSelection());

  Press(in, SDLK_A, SDL_KMOD_LCTRL);
  Press(in, SDLK_BACKSPACE);
  assert(in.buf.empty() && in.cursor == 0);
}

void test_text_input_plain_arrow_drops_selection()
{
  TextInput in = Focused("abc", 0);
  Press(in, SDLK_END, SDL_KMOD_LSHIFT);
  assert(in.HasSelection());
  Press(in, SDLK_HOME);
  assert(in.sel_start == (size_t)-1 && in.cursor == 0);
}

void test_text_input_recovers_from_stale_cursor()
{
  // Callers assign buf directly (the file picker, the web address bar), so a
  // cursor past the end or inside a glyph must not throw or split it.
  TextInput in = Focused("x", 40);
  SDL_Event e = Text("y");
  assert(in.HandleEvent(e));
  assert(in.buf == "xy" && in.cursor == 2);

  in = Focused("\xC4\x8D", 1);  // inside "č": snaps to its start
  Press(in, SDLK_DELETE);
  assert(in.buf.empty() && in.cursor == 0);
}

void test_text_input_invalid_bytes_are_single_glyphs()
{
  TextInput in = Focused("a\xFF" "b", 3);
  Press(in, SDLK_LEFT); assert(in.cursor == 2);
  Press(in, SDLK_BACKSPACE);
  assert(in.buf == "ab" && in.cursor == 1);
}

void test_text_input_shift_extends_from_first_anchor()
{
  // Shift+Left then Shift+Home keeps the selection's original end.
  TextInput in = Focused("abcdef", 4);
  Press(in, SDLK_LEFT, SDL_KMOD_LSHIFT);
  Press(in, SDLK_HOME, SDL_KMOD_LSHIFT);
  assert(in.sel_start == 4 && in.cursor == 0);
  Press(in, SDLK_DELETE);
  assert(in.buf == "ef" && in.cursor == 0 && !in.HasSelection());
}

void test_text_input_arrow_collapses_to_selection_edge()
{
  // Selected leftwards from 4 to 1: Right goes to 4, Left to 1, not one step.
  TextInput in = Focused("abcdef", 4);
  for (int i = 0; i < 3; i++) Press(in, SDLK_LEFT, SDL_KMOD_LSHIFT);
  Press(in, SDLK_RIGHT);
  assert(in.cursor == 4 && !in.HasSelection());
  for (int i = 0; i < 3; i++) Press(in, SDLK_LEFT, SDL_KMOD_LSHIFT);
  Press(in, SDLK_LEFT);
  assert(in.cursor == 1 && !in.HasSelection());
}

void test_text_input_leaves_other_keys()
{
  // Enter, Escape, Tab and Up/Down are the owner's (submit, close, history).
  TextInput in = Focused("abc", 1);
  for (SDL_Keycode key : {SDLK_RETURN, SDLK_ESCAPE, SDLK_TAB, SDLK_UP, SDLK_DOWN}) {
    SDL_Event e = Key(key);
    assert(!in.HandleEvent(e));
  }
  assert(in.buf == "abc" && in.cursor == 1);

  // Copy with nothing selected is used but changes nothing.
  Press(in, SDLK_C, SDL_KMOD_LCTRL);
  Press(in, SDLK_X, SDL_KMOD_LCTRL);
  assert(in.buf == "abc" && in.cursor == 1);
}

static bool _ClipboardWorks()
{
  if (!Clipboard::SetText("probe")) return false;
  if (Clipboard::GetText() == "probe") return true;
  printf("  (skipping: the clipboard does not hold text here)\n");
  return false;
}

void test_text_input_cut_and_paste()
{
  if (!_ClipboardWorks()) return;
  // Cut "č€", then paste it over "a": multi-byte text round-trips whole.
  TextInput in = Focused("a\xC4\x8D\xE2\x82\xAC" "b", 1);
  Press(in, SDLK_RIGHT, SDL_KMOD_LSHIFT);
  Press(in, SDLK_RIGHT, SDL_KMOD_LSHIFT);
  Press(in, SDLK_X, SDL_KMOD_LCTRL);
  assert(in.buf == "ab" && in.cursor == 1);
  Press(in, SDLK_HOME);
  Press(in, SDLK_RIGHT, SDL_KMOD_LSHIFT);
  Press(in, SDLK_V, SDL_KMOD_LCTRL);
  assert(in.buf == "\xC4\x8D\xE2\x82\xAC" "b" && in.cursor == 5 && !in.HasSelection());
}

REGISTER_TEST(test_text_input_ignores_events_unfocused);
REGISTER_TEST(test_text_input_steps_over_multibyte_glyphs);
REGISTER_TEST(test_text_input_shift_selects_and_typing_replaces);
REGISTER_TEST(test_text_input_plain_arrow_drops_selection);
REGISTER_TEST(test_text_input_recovers_from_stale_cursor);
REGISTER_TEST(test_text_input_invalid_bytes_are_single_glyphs);
REGISTER_TEST(test_text_input_shift_extends_from_first_anchor);
REGISTER_TEST(test_text_input_leaves_other_keys);
REGISTER_TEST(test_text_input_cut_and_paste);
REGISTER_TEST(test_text_input_arrow_collapses_to_selection_edge);
