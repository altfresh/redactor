#include "test_common.hpp"
#include "Redactor/Command.hpp"
#include "Redactor/Keymap.hpp"
#include <cassert>
#include <string>

static KeyChord _Chord(U8 mods, SDL_Keycode key)
{
  return KeyChord{mods, key};
}

static Command _Command(std::string id, std::string shortcut)
{
  Command command;
  command.id = std::move(id);
  command.default_shortcut = std::move(shortcut);
  return command;
}

void test_keymap_parse()
{
  assert(ParseKeyChord("Ctrl+Shift+P") == _Chord(KEYMOD_CTRL | KEYMOD_SHIFT, SDLK_P));
  assert(ParseKeyChord("ctrl+shift+p") == _Chord(KEYMOD_CTRL | KEYMOD_SHIFT, SDLK_P));
  assert(ParseKeyChord("Alt+Left") == _Chord(KEYMOD_ALT, SDLK_LEFT));
  assert(ParseKeyChord("Cmd+S") == _Chord(KEYMOD_CMD, SDLK_S));
  assert(ParseKeyChord("Super+S") == _Chord(KEYMOD_CMD, SDLK_S));
  assert(ParseKeyChord("Ctrl+PageDown") == _Chord(KEYMOD_CTRL, SDLK_PAGEDOWN));
  assert(ParseKeyChord("Ctrl+PgDn") == _Chord(KEYMOD_CTRL, SDLK_PAGEDOWN));
  assert(ParseKeyChord("F5") == _Chord(0, SDLK_F5));
  assert(ParseKeyChord("Shift+F12") == _Chord(KEYMOD_SHIFT, SDLK_F12));
  assert(ParseKeyChord("F13") == _Chord(0, SDLK_F13));
  assert(ParseKeyChord("Ctrl+=") == _Chord(KEYMOD_CTRL, SDLK_EQUALS));
  assert(ParseKeyChord("Ctrl+-") == _Chord(KEYMOD_CTRL, SDLK_MINUS));
  assert(ParseKeyChord("Ctrl++") == _Chord(KEYMOD_CTRL, SDLK_PLUS));
  assert(ParseKeyChord("Ctrl+`") == _Chord(KEYMOD_CTRL, SDLK_GRAVE));
  assert(ParseKeyChord("Ctrl+,") == _Chord(KEYMOD_CTRL, SDLK_COMMA));
  assert(ParseKeyChord("Escape") == _Chord(0, SDLK_ESCAPE));
  assert(!ParseKeyChord("Ctrl+"));
  assert(!ParseKeyChord("Ctrl+Nonsense"));
  assert(!ParseKeyChord("Hyper+A"));
  assert(!ParseKeyChord(""));

  auto seq = ParseKeySequence("Ctrl+K Ctrl+W");
  assert(seq && seq->size() == 2);
  assert((*seq)[0] == _Chord(KEYMOD_CTRL, SDLK_K) && (*seq)[1] == _Chord(KEYMOD_CTRL, SDLK_W));
  seq = ParseKeySequence("Ctrl+W V"); // later chords may be plain characters
  assert(seq && seq->size() == 2 && (*seq)[1] == _Chord(0, SDLK_V));
  // A plain character first would stop it being typed.
  assert(!ParseKeySequence(":w"));
  assert(!ParseKeySequence("/"));
  assert(!ParseKeySequence("Shift+A"));
  assert(!ParseKeySequence("g g"));
  assert(ParseKeySequence("F2") && ParseKeySequence("Shift+Tab"));
  assert(!ParseKeySequence("Ctrl+K Bogus"));

  auto bindings = ParseKeyBindings("Ctrl+Tab, Ctrl+PageDown");
  assert(bindings.size() == 2 && bindings[1][0] == _Chord(KEYMOD_CTRL, SDLK_PAGEDOWN));
  bindings = ParseKeyBindings("Ctrl+,, Ctrl+Shift+,");
  assert(bindings.size() == 2);
  assert(bindings[0][0] == _Chord(KEYMOD_CTRL, SDLK_COMMA));
  assert(bindings[1][0] == _Chord(KEYMOD_CTRL | KEYMOD_SHIFT, SDLK_COMMA));
  bindings = ParseKeyBindings(":w, Ctrl+S"); // the bad one is left out
  assert(bindings.size() == 1 && bindings[0][0] == _Chord(KEYMOD_CTRL, SDLK_S));
  assert(ParseKeyBindings("").empty());
}

void test_keymap_format()
{
  assert(FormatKeyChord(_Chord(KEYMOD_CTRL | KEYMOD_SHIFT, SDLK_P)) == "Ctrl+Shift+P");
  assert(FormatKeyChord(_Chord(KEYMOD_CTRL, SDLK_PAGEDOWN)) == "Ctrl+PageDown");
  assert(FormatKeyChord(_Chord(KEYMOD_ALT, SDLK_RETURN)) == "Alt+Enter");
  assert(FormatKeyChord(_Chord(0, SDLK_F12)) == "F12");
  assert(FormatKeyChord(_Chord(KEYMOD_CTRL, SDLK_SPACE)) == "Ctrl+Space");
  assert(FormatKeyChord(_Chord(KEYMOD_CTRL, SDLK_EQUALS)) == "Ctrl+=");
  assert(FormatKeySequence({_Chord(KEYMOD_CTRL, SDLK_K), _Chord(KEYMOD_CTRL, SDLK_I)}) == "Ctrl+K Ctrl+I");

  // Whatever is formatted parses back to the same keys.
  const char *round_trips[] = {"Ctrl+Shift+Alt+Cmd+X", "Ctrl+PageUp", "Shift+Tab", "Ctrl+K Ctrl+W", "Ctrl+Space", "F24", "Ctrl+,"};
  for (const char *text : round_trips) {
    auto keys = ParseKeySequence(text);
    assert(keys);
    assert(FormatKeySequence(*keys) == text);
  }
}

void test_keymap_feed()
{
  std::vector<Command> commands = {
    _Command("save", "Ctrl+S"),
    _Command("palette", "Ctrl+Shift+P, F1"),
    _Command("closeAll", "Ctrl+K Ctrl+W"),
    _Command("hover", "Ctrl+K Ctrl+I"),
    _Command("kill", "Ctrl+K"), // also the start of the two above
    _Command("save2", "Ctrl+S"), // shares Ctrl+S, after "save"
    _Command("none", ""),
  };
  Keymap keymap;
  keymap.Build(commands, {});
  assert(keymap.ShortcutText("palette") == "Ctrl+Shift+P, F1");
  assert(keymap.ShortcutText("none").empty());

  // A single chord: every command with it, in registration order.
  auto result = keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_S));
  assert(result.kind == Keymap::Result::Kind::COMMANDS);
  assert(result.commands.size() == 2 && result.commands[0] == "save" && result.commands[1] == "save2");
  assert(!result.feed_again);

  // Not a shortcut.
  result = keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_Q));
  assert(result.kind == Keymap::Result::Kind::NONE && !result.feed_again);

  // A sequence: the first chord waits, the second runs it.
  result = keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_K));
  assert(result.kind == Keymap::Result::Kind::PENDING);
  assert(keymap.pending.size() == 1);
  result = keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_W));
  assert(result.kind == Keymap::Result::Kind::COMMANDS && result.commands.size() == 1 && result.commands[0] == "closeAll");
  assert(keymap.pending.empty());

  // A sequence that goes nowhere: what its start is on its own ("kill"),
  // then the key afresh.
  result = keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_K));
  assert(result.kind == Keymap::Result::Kind::PENDING);
  result = keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_S));
  assert(result.kind == Keymap::Result::Kind::COMMANDS && result.feed_again);
  assert(result.commands.size() == 1 && result.commands[0] == "kill");
  assert(keymap.pending.empty());
  result = keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_S));
  assert(result.kind == Keymap::Result::Kind::COMMANDS && result.commands[0] == "save");

  // Reset drops a half-typed sequence.
  keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_K));
  keymap.Reset();
  result = keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_I));
  assert(result.kind == Keymap::Result::Kind::NONE);
}

void test_keymap_overrides()
{
  std::vector<Command> commands = {
    _Command("save", "Ctrl+S"),
    _Command("palette", "Ctrl+Shift+P"),
    _Command("find", "Ctrl+F"),
  };
  Keymap keymap;
  keymap.Build(commands, {{"save", "Ctrl+Alt+S, Ctrl+K S"}, {"find", ""}, {"unknown.command", "Ctrl+U"}});
  assert(keymap.ShortcutText("save") == "Ctrl+Alt+S, Ctrl+K S");
  assert(keymap.ShortcutText("palette") == "Ctrl+Shift+P");
  assert(keymap.ShortcutText("find").empty()); // unbound
  assert(keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_S)).kind == Keymap::Result::Kind::NONE);
  assert(keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_F)).kind == Keymap::Result::Kind::NONE);
  assert(keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_U)).kind == Keymap::Result::Kind::NONE);
  assert(keymap.Feed(_Chord(KEYMOD_CTRL, SDLK_K)).kind == Keymap::Result::Kind::PENDING);
  auto result = keymap.Feed(_Chord(0, SDLK_S));
  assert(result.kind == Keymap::Result::Kind::COMMANDS && result.commands[0] == "save");
}

void test_keymap_from_event()
{
  SDL_KeyboardEvent key = {};
  key.key = SDLK_LCTRL;
  key.scancode = SDL_SCANCODE_LCTRL;
  key.mod = SDL_KMOD_LCTRL;
  assert(!KeyChordFromEvent(key)); // a modifier alone

  key.key = SDLK_P;
  key.scancode = SDL_SCANCODE_P;
  key.mod = SDL_KMOD_LCTRL | SDL_KMOD_RSHIFT;
  assert(KeyChordFromEvent(key) == _Chord(KEYMOD_CTRL | KEYMOD_SHIFT, SDLK_P));

  key.key = SDLK_KP_ENTER;
  key.scancode = SDL_SCANCODE_KP_ENTER;
  key.mod = SDL_KMOD_LALT;
  assert(KeyChordFromEvent(key) == _Chord(KEYMOD_ALT, SDLK_RETURN));
}

REGISTER_TEST(test_keymap_parse);
REGISTER_TEST(test_keymap_format);
REGISTER_TEST(test_keymap_feed);
REGISTER_TEST(test_keymap_overrides);
REGISTER_TEST(test_keymap_from_event);
