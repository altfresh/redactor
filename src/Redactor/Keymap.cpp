#include "Keymap.hpp"
#include "Services/Command.hpp"
#include "SDL3/SDL_keyboard.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace {

struct NamedKey
{
  const char *name;
  SDL_Keycode key;
};

// The first name for a key is the one FormatKeyChord writes.
const NamedKey NAMED_KEYS[] = {
  {"Enter", SDLK_RETURN}, {"Return", SDLK_RETURN},
  {"Tab", SDLK_TAB},
  {"Space", SDLK_SPACE},
  {"Esc", SDLK_ESCAPE}, {"Escape", SDLK_ESCAPE},
  {"Backspace", SDLK_BACKSPACE},
  {"Delete", SDLK_DELETE}, {"Del", SDLK_DELETE},
  {"Insert", SDLK_INSERT}, {"Ins", SDLK_INSERT},
  {"Home", SDLK_HOME}, {"End", SDLK_END},
  {"PageUp", SDLK_PAGEUP}, {"PgUp", SDLK_PAGEUP},
  {"PageDown", SDLK_PAGEDOWN}, {"PgDn", SDLK_PAGEDOWN},
  {"Left", SDLK_LEFT}, {"Right", SDLK_RIGHT}, {"Up", SDLK_UP}, {"Down", SDLK_DOWN},
  // Spelled out, for the ones awkward to write in a shortcut.
  {"Plus", SDLK_PLUS}, {"Minus", SDLK_MINUS}, {"Comma", SDLK_COMMA}, {"Period", SDLK_PERIOD},
  {"Slash", SDLK_SLASH}, {"Backslash", SDLK_BACKSLASH}, {"Backquote", SDLK_GRAVE},
};

auto _Lower(std::string_view text) -> std::string
{
  std::string out(text);
  for (char &c : out) c = (char)std::tolower((unsigned char)c);
  return out;
}

auto _Trim(std::string_view text) -> std::string_view
{
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
  return text;
}

auto _ParseKey(std::string_view name) -> SDL_Keycode
{
  if (name.size() == 1) {
    unsigned char c = (unsigned char)name[0];
    if (std::isalpha(c)) return (SDL_Keycode)std::tolower(c);
    if (c > ' ' && c < 127) return (SDL_Keycode)c; // digits and punctuation
    return SDLK_UNKNOWN;
  }
  std::string lower = _Lower(name);
  for (const NamedKey &named : NAMED_KEYS) {
    if (_Lower(named.name) == lower) return named.key;
  }
  if (lower.size() >= 2 && lower[0] == 'f' && std::isdigit((unsigned char)lower[1])) {
    int n = std::atoi(lower.c_str() + 1);
    if (n >= 1 && n <= 12) return SDLK_F1 + (n - 1);
    if (n >= 13 && n <= 24) return SDLK_F13 + (n - 13);
  }
  return SDLK_UNKNOWN;
}

auto _IsCharacterKey(SDL_Keycode key) -> bool
{
  return key >= ' ' && key < 127;
}

} // namespace

auto ParseKeyChord(std::string_view text) -> std::optional<KeyChord>
{
  text = _Trim(text);
  if (text.empty()) return std::nullopt;
  KeyChord chord;
  // The key is after the last '+', unless it's the plus key: "+", "Ctrl++".
  size_t key_start;
  if (text == "+") key_start = 0;
  else if (text.size() >= 2 && text.ends_with("++")) key_start = text.size() - 1;
  else {
    size_t plus = text.rfind('+');
    key_start = plus == std::string_view::npos ? 0 : plus + 1;
  }
  std::string_view mods = key_start > 0 ? text.substr(0, key_start - 1) : std::string_view();
  std::string_view key = text.substr(key_start);
  if (key.empty()) return std::nullopt;

  while (!mods.empty()) {
    size_t plus = mods.find('+');
    std::string mod = _Lower(_Trim(mods.substr(0, plus)));
    if (mod == "ctrl" || mod == "control") chord.mods |= KEYMOD_CTRL;
    else if (mod == "shift") chord.mods |= KEYMOD_SHIFT;
    else if (mod == "alt" || mod == "option") chord.mods |= KEYMOD_ALT;
    else if (mod == "cmd" || mod == "command" || mod == "meta" || mod == "super" || mod == "win" || mod == "gui") {
      chord.mods |= KEYMOD_CMD;
    } else {
      return std::nullopt;
    }
    if (plus == std::string_view::npos) break;
    mods.remove_prefix(plus + 1);
  }
  chord.key = _ParseKey(key);
  if (chord.key == SDLK_UNKNOWN) return std::nullopt;
  return chord;
}

auto ParseKeySequence(std::string_view text) -> std::optional<KeySequence>
{
  KeySequence keys;
  size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && text[i] == ' ') i++;
    size_t end = text.find(' ', i);
    if (end == std::string_view::npos) end = text.size();
    if (end > i) {
      std::optional<KeyChord> chord = ParseKeyChord(text.substr(i, end - i));
      if (!chord) return std::nullopt;
      keys.push_back(*chord);
    }
    i = end;
  }
  if (keys.empty()) return std::nullopt;
  const KeyChord &first = keys[0];
  if (!(first.mods & (KEYMOD_CTRL | KEYMOD_ALT | KEYMOD_CMD)) && _IsCharacterKey(first.key)) {
    return std::nullopt; // would take that character away from typing
  }
  return keys;
}

auto ParseKeyBindings(std::string_view text) -> std::vector<KeySequence>
{
  std::vector<KeySequence> out;
  size_t start = 0;
  while (start <= text.size()) {
    size_t comma = text.find(',', start);
    // "Ctrl+," is the comma key, not a separator.
    while (comma != std::string_view::npos && comma > start && text[comma - 1] == '+') {
      comma = text.find(',', comma + 1);
    }
    std::string_view part = text.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start);
    if (auto keys = ParseKeySequence(_Trim(part))) out.push_back(*keys);
    if (comma == std::string_view::npos) break;
    start = comma + 1;
  }
  return out;
}

auto FormatKeyChord(const KeyChord &chord) -> std::string
{
  std::string out;
  if (chord.mods & KEYMOD_CTRL) out += "Ctrl+";
  if (chord.mods & KEYMOD_SHIFT) out += "Shift+";
  if (chord.mods & KEYMOD_ALT) out += "Alt+";
  if (chord.mods & KEYMOD_CMD) out += "Cmd+";
  for (const NamedKey &named : NAMED_KEYS) {
    if (named.key == chord.key && !_IsCharacterKey(named.key)) return out + named.name;
  }
  if (chord.key == SDLK_SPACE) return out + "Space";
  if (chord.key >= SDLK_F1 && chord.key <= SDLK_F12) return out + "F" + std::to_string(chord.key - SDLK_F1 + 1);
  if (chord.key >= SDLK_F13 && chord.key <= SDLK_F24) return out + "F" + std::to_string(chord.key - SDLK_F13 + 13);
  if (_IsCharacterKey(chord.key)) return out + (char)std::toupper((int)chord.key);
  const char *name = SDL_GetKeyName(chord.key);
  return out + (name ? name : "?");
}

auto FormatKeySequence(const KeySequence &keys) -> std::string
{
  std::string out;
  for (const KeyChord &chord : keys) {
    if (!out.empty()) out += ' ';
    out += FormatKeyChord(chord);
  }
  return out;
}

auto KeyChordFromEvent(const SDL_KeyboardEvent &key) -> std::optional<KeyChord>
{
  switch (key.key) {
  case SDLK_LCTRL: case SDLK_RCTRL:
  case SDLK_LSHIFT: case SDLK_RSHIFT:
  case SDLK_LALT: case SDLK_RALT:
  case SDLK_LGUI: case SDLK_RGUI:
  case SDLK_MODE:
    return std::nullopt;
  default:
    break;
  }
  KeyChord chord;
  if (key.mod & SDL_KMOD_CTRL) chord.mods |= KEYMOD_CTRL;
  if (key.mod & SDL_KMOD_SHIFT) chord.mods |= KEYMOD_SHIFT;
  if (key.mod & SDL_KMOD_ALT) chord.mods |= KEYMOD_ALT;
  if (key.mod & SDL_KMOD_GUI) chord.mods |= KEYMOD_CMD;
  // The key as if Shift weren't held (SDL's keycode follows Shift: Shift+=
  // is '+'), so Ctrl+Shift+= is that, not Ctrl+Shift++.
  chord.key = SDL_GetKeyFromScancode(key.scancode, SDL_KMOD_NONE, true);
  if (chord.key == SDLK_UNKNOWN) chord.key = key.key;
  if (chord.key == SDLK_KP_ENTER) chord.key = SDLK_RETURN;
  if (chord.key >= 'A' && chord.key <= 'Z') chord.key = chord.key - 'A' + 'a';
  return chord;
}

void Keymap::Build(const std::vector<Command> &commands, const std::unordered_map<std::string, std::string> &overrides)
{
  this->generation++;
  this->bindings.clear();
  for (const Command &command : commands) {
    auto it = overrides.find(command.id);
    const std::string &text = it != overrides.end() ? it->second : command.default_shortcut;
    for (KeySequence &keys : ParseKeyBindings(text)) {
      this->bindings.push_back({std::move(keys), command.id});
    }
  }
  this->Reset();
}

auto Keymap::BindingsFor(std::string_view command) const -> std::vector<KeySequence>
{
  std::vector<KeySequence> out;
  for (const Binding &binding : this->bindings) {
    if (binding.command == command) out.push_back(binding.keys);
  }
  return out;
}

auto Keymap::ShortcutText(std::string_view command) const -> std::string
{
  std::string out;
  for (const KeySequence &keys : this->BindingsFor(command)) {
    if (!out.empty()) out += ", ";
    out += FormatKeySequence(keys);
  }
  return out;
}

void Keymap::Reset()
{
  this->pending.clear();
  this->pending_exact.clear();
}

auto Keymap::Feed(const KeyChord &chord) -> Result
{
  KeySequence keys = this->pending;
  keys.push_back(chord);

  std::vector<std::string> exact;
  bool longer = false;
  for (const Binding &binding : this->bindings) {
    if (binding.keys.size() < keys.size()) continue;
    if (!std::equal(keys.begin(), keys.end(), binding.keys.begin())) continue;
    if (binding.keys.size() == keys.size()) exact.push_back(binding.command);
    else longer = true;
  }

  Result result;
  if (longer) {
    // Wait for the next key; these keys alone might be a shortcut too.
    this->pending = std::move(keys);
    this->pending_exact = std::move(exact);
    result.kind = Result::Kind::PENDING;
    return result;
  }
  if (!this->pending.empty() && exact.empty()) {
    // The sequence went nowhere: what the keys before this one make on their
    // own, then this key afresh.
    result.commands = std::move(this->pending_exact);
    result.kind = result.commands.empty() ? Result::Kind::NONE : Result::Kind::COMMANDS;
    result.feed_again = true;
    this->Reset();
    return result;
  }
  this->Reset();
  if (!exact.empty()) {
    result.kind = Result::Kind::COMMANDS;
    result.commands = std::move(exact);
  }
  return result;
}
