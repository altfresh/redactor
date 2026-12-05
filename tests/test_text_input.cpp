#include "test_common.hpp"
#include "UI/TextInput.hpp"
#include <cassert>
#include <cstring>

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

REGISTER_TEST(test_text_input_ignores_events_unfocused);
REGISTER_TEST(test_text_input_steps_over_multibyte_glyphs);
REGISTER_TEST(test_text_input_shift_selects_and_typing_replaces);
REGISTER_TEST(test_text_input_plain_arrow_drops_selection);
REGISTER_TEST(test_text_input_recovers_from_stale_cursor);
REGISTER_TEST(test_text_input_invalid_bytes_are_single_glyphs);
