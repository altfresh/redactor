#pragma once

// Which key presses run which commands: each command's default shortcut
// (Command::default_shortcut) unless redactor.toml's [keybindings] (written
// by the Keybindings view and the keymap presets) says otherwise. Shortcuts
// are written like "Ctrl+Shift+P", sequences like "Ctrl+K Ctrl+W", and
// several for one command separated by commas: "Ctrl+Tab, Ctrl+PageDown".

#include "Basics/Types.hpp"
#include "SDL3/SDL_events.h"
#include "SDL3/SDL_keycode.h"
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct Command;

enum KeyMod : U8
{
  KEYMOD_CTRL  = 1,
  KEYMOD_SHIFT = 2,
  KEYMOD_ALT   = 4,
  KEYMOD_CMD   = 8, // the GUI key: Cmd on macOS, Super elsewhere
};

struct KeyChord
{
  U8 mods = 0;
  SDL_Keycode key = SDLK_UNKNOWN;

  bool operator==(const KeyChord &other) const = default;
};

using KeySequence = std::vector<KeyChord>;

// One chord, or nullopt if it isn't one ("Ctrl+", "Ctrl+Nonsense").
auto ParseKeyChord(std::string_view text) -> std::optional<KeyChord>;
// A sequence of chords separated by spaces. nullopt if a chord doesn't
// parse, or the first one is a plain character key (with or without Shift):
// bound to a command, it would stop that character being typed. So ":w" and
// "/" from vim aren't shortcuts; "Ctrl+W V" is.
auto ParseKeySequence(std::string_view text) -> std::optional<KeySequence>;
// Comma-separated sequences; the ones that don't parse are left out.
auto ParseKeyBindings(std::string_view text) -> std::vector<KeySequence>;

auto FormatKeyChord(const KeyChord &chord) -> std::string;
auto FormatKeySequence(const KeySequence &keys) -> std::string;

// The chord a key press is, or nullopt for a press of a modifier alone.
auto KeyChordFromEvent(const SDL_KeyboardEvent &key) -> std::optional<KeyChord>;

struct Keymap
{
  struct Binding
  {
    KeySequence keys;
    std::string command;
  };
  // In the order commands were registered: when several commands share a
  // shortcut, the first that is willing (its `when` holds, its execute
  // returns true) gets the key.
  std::vector<Binding> bindings;
  // Bumped by Build, so whatever shows the shortcuts (the palette's rows) can
  // tell they changed.
  U64 generation = 0;

  // Rebuilds the bindings: `overrides` (command id to shortcut text; empty
  // text: no shortcut) replace a command's default. Also clears any pending
  // sequence.
  void Build(const std::vector<Command> &commands, const std::unordered_map<std::string, std::string> &overrides);
  auto BindingsFor(std::string_view command) const -> std::vector<KeySequence>;
  // "Ctrl+Shift+P" or "Ctrl+Tab, Ctrl+PageDown", for showing; empty if none.
  auto ShortcutText(std::string_view command) const -> std::string;

  // Feeding key presses, one chord at a time.
  struct Result
  {
    enum class Kind
    {
      NONE,     // not a shortcut: handle the key as usual
      PENDING,  // the start of a sequence: the key is used, wait for the next
      COMMANDS, // run the first of `commands` that will (in order)
    };
    Kind kind = Kind::NONE;
    std::vector<std::string> commands;
    // The sequence didn't continue with this key: after running `commands`
    // (the shorter shortcut the keys so far make, if any), feed the key again.
    bool feed_again = false;
  };
  auto Feed(const KeyChord &chord) -> Result;
  void Reset();

  KeySequence pending;                    // the keys of a sequence typed so far
  std::vector<std::string> pending_exact; // ...and what they'd run on their own
};
