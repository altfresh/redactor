#include "Config.hpp"
#include "Doctor/Doctor.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Basics/FS.hpp"
#include "Terminal/TermColor.hpp"
#include "Basics/TomlValue.hpp"
#include "UI/Theme.hpp"
#include <cmath>
#include <cstdlib>
#include <optional>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <map>
#include <span>
#include <tuple>
#include <concepts>

// "#RRGGBB", or "#RRGGBBAA" for a color that's see-through.
auto Config::ParseHex(std::string_view hex) -> std::optional<Rgba>
{
  if ((hex.length() != 7 && hex.length() != 9) || hex[0] != '#') {
    return std::nullopt;
  }

  UZ digits = hex.length() - 1;
  char buf[9];
  memcpy(buf, hex.data() + 1, digits);
  buf[digits] = '\0';

  char *end;
  unsigned long n = strtoul(buf, &end, 16);
  if (end != buf + digits) {
    return std::nullopt;
  }

  return digits == 6 ? (Rgba)((n<<8)|0xFF) : (Rgba)n;
}

// Every color each theme defines. [colors] in the config changes some of
// them (Config::color_overrides), whichever theme is on.
static const std::pair<const char *, Rgba> _DARK_PALETTE[] = {
  {"ui.text",       0xCCCCCCFF},
  {"ui.background", 0x333333FF},

  {"terminal.background", 0x222222FF},
  {"terminal.default",    0xCCCCCCFF},
  {"terminal.black",      0x000000FF},
  {"terminal.red",        0xEE3333FF},
  {"terminal.green",      0x33EE33FF},
  {"terminal.yellow",     0xEEEE33FF},
  {"terminal.blue",       0x3333EEFF},
  {"terminal.cyan",       0x33EEEEFF},
  {"terminal.magenta",    0xEE33EEFF},
  {"terminal.white",      0xEEEEEEFF},
  {"terminal.light_black",   0x777777FF},
  {"terminal.light_red",     0xFF7777FF},
  {"terminal.light_green",   0x77FF77FF},
  {"terminal.light_yellow",  0xFFFF77FF},
  {"terminal.light_blue",    0x7777FFFF},
  {"terminal.light_cyan",    0x77FFFFFF},
  {"terminal.light_magenta", 0xFF77FFFF},
  {"terminal.light_white",   0xFFFFFFFF},

  {"editor.scope.keyword",   0xFF77FFFF},
  {"editor.scope.function",  0x7777FFFF},
  {"editor.scope.type",      0xBBBBBBFF},
  {"editor.scope.constant",  0xFF7777FF},
  {"editor.scope.string",    0xFFFF77FF},
  {"editor.scope.variable",  0xFFFF77FF},
  {"editor.scope.comment",   0x888888FF},
  {"editor.scope.tag",       0xFF7777FF},
  {"editor.scope.tag.error", 0xFF3333FF},
  {"editor.scope.attribute", 0x77FFFFFF},
  {"editor.scope.punctuation.bracket",   0xAAAAAAFF},
  {"editor.scope.punctuation.delimiter", 0x888888FF},
  {"editor.scope.punctuation.special",   0xFF77FFFF},
  {"editor.scope.string.escape",  0xFFFF77FF},
  {"editor.scope.text.title",     0xFF7777FF},
  {"editor.scope.text.literal",   0x75E15CFF},
  {"editor.scope.text.uri",       0x7777FFFF},
  {"editor.scope.text.reference", 0x7777FFFF},
  {"editor.scope.text.emphasis",  0xFFCC77FF},
  {"editor.scope.text.strong",    0xFFAA44FF},
  {"editor.scope.diff.plus",      0x75E15CFF},
  {"editor.scope.diff.minus",     0xFF7777FF},
  {"editor.scope.diff.delta",     0xFFCC77FF},
  {"editor.scope.macro",          0xBD77FFFF},
  {"editor.scope.parameter",      0xFFA550FF},
  {"editor.scope.property",       0x4EC9B0FF},
  {"editor.scope.enumMember",     0x4FC1FFFF},
  {"editor.scope.namespace",      0x4EC9B0FF},
  {"editor.scope.number",         0xB5CEA8FF},
  {"editor.scope.operator",       0xD4D4D4FF},
  {"editor.inlay_hint.text",       0x888888FF},
  {"editor.inlay_hint.background", 0x33333388},
  {"editor.spellcheck.underline",  0x4FA8FFDD},

  {"editor.gutter.border",    0x444444FF},
  {"editor.gutter.text",      0xBBBBBBFF},
  {"editor.cursor",           0x8888FFFF},
  {"editor.cursor_unfocused", 0x444444FF},
  {"editor.background",       0x222222FF},
  {"editor.current_line",     0x333333FF},
  {"editor.line_highlight",   0x4C6AD4FF},
  // Uses of the symbol under the cursor; writes to it.
  {"editor.symbol_highlight",       0xFFFFFF26},
  {"editor.symbol_highlight.write", 0xFFAA5540},
  {"editor.text",             0xEEEEEEFF},
  {"editor.scrollbar.track",  0xFFFFFF22},
  {"editor.scrollbar.thumb",  0xFFFFFF66},
};

static const std::pair<const char *, Rgba> _LIGHT_PALETTE[] = {
  {"ui.text",       0x222222FF},
  {"ui.background", 0xE6E6E6FF},

  {"terminal.background", 0xFFFFFFFF},
  {"terminal.default",    0x333333FF},
  {"terminal.black",      0x000000FF},
  {"terminal.red",        0xCC0000FF},
  {"terminal.green",      0x008800FF},
  {"terminal.yellow",     0xAA5500FF},
  {"terminal.blue",       0x0000CCFF},
  {"terminal.cyan",       0x008888FF},
  {"terminal.magenta",    0xCC00CCFF},
  {"terminal.white",      0xAAAAAAFF},
  {"terminal.light_black",   0x555555FF},
  {"terminal.light_red",     0xFF5555FF},
  {"terminal.light_green",   0x55FF55FF},
  {"terminal.light_yellow",  0xFFFF55FF},
  {"terminal.light_blue",    0x5555FFFF},
  {"terminal.light_cyan",    0x55FFFFFF},
  {"terminal.light_magenta", 0xFF55FFFF},
  {"terminal.light_white",   0xFFFFFFFF},

  {"editor.scope.keyword",   0x880088FF},
  {"editor.scope.function",  0x0000AAFF},
  {"editor.scope.type",      0x444444FF},
  {"editor.scope.constant",  0xAA0000FF},
  {"editor.scope.string",    0x008800FF},
  {"editor.scope.variable",  0x222222FF},
  {"editor.scope.comment",   0x777777FF},
  {"editor.scope.tag",       0xAA0000FF},
  {"editor.scope.tag.error", 0xDD0000FF},
  {"editor.scope.attribute", 0x007777FF},
  {"editor.scope.punctuation.bracket",   0x555555FF},
  {"editor.scope.punctuation.delimiter", 0x777777FF},
  {"editor.scope.punctuation.special",   0x880088FF},
  {"editor.scope.string.escape",  0x006600FF},
  {"editor.scope.text.title",     0xAA0000FF},
  {"editor.scope.text.literal",   0x1E7A1EFF},
  {"editor.scope.text.uri",       0x0000AAFF},
  {"editor.scope.text.reference", 0x0000AAFF},
  {"editor.scope.text.emphasis",  0x8A5A00FF},
  {"editor.scope.text.strong",    0xA04A00FF},
  {"editor.scope.macro",          0x770088FF},
  {"editor.scope.parameter",      0xB55A00FF},
  {"editor.scope.property",       0x007080FF},
  {"editor.scope.enumMember",     0x0055AAFF},
  {"editor.scope.namespace",      0x333333FF},
  {"editor.scope.number",         0x098658FF},
  {"editor.scope.operator",       0x444444FF},
  {"editor.inlay_hint.text",       0x888888FF},
  {"editor.inlay_hint.background", 0xDDDDDD88},
  {"editor.spellcheck.underline",  0x1A6FD8DD},

  {"editor.gutter.border",    0xCCCCCCFF},
  {"editor.gutter.text",      0x888888FF},
  {"editor.cursor",           0x0000FFFF},
  {"editor.cursor_unfocused", 0x888888FF},
  {"editor.background",       0xF5F5F5FF},
  {"editor.current_line",     0xEAEAEAFF},
  {"editor.line_highlight",   0xBBDDFFFF},
  {"editor.symbol_highlight",       0x0000001A},
  {"editor.symbol_highlight.write", 0xCC660033},
  {"editor.text",             0x222222FF},
  {"editor.scrollbar.track",  0x00000014},
  {"editor.scrollbar.thumb",  0x00000040},
};

// Green phosphor on black. What a program means by red, yellow or blue still
// has to read as that, so those keep a hue of their own.
static const std::pair<const char *, Rgba> _HACKER_PALETTE[] = {
  {"ui.text",       0x66E07AFF},
  {"ui.background", 0x0D260DFF},

  {"terminal.background", 0x030A04FF},
  {"terminal.default",    0x33FF66FF},
  {"terminal.black",      0x0A1F0DFF},
  {"terminal.red",        0xFF5555FF},
  {"terminal.green",      0x22CC4AFF},
  {"terminal.yellow",     0xD7E05AFF},
  {"terminal.blue",       0x3FA7C9FF},
  {"terminal.cyan",       0x3FE0B5FF},
  {"terminal.magenta",    0xB08CE0FF},
  {"terminal.white",      0xB8F5C4FF},
  {"terminal.light_black",   0x3F7A4CFF},
  {"terminal.light_red",     0xFF8080FF},
  {"terminal.light_green",   0x66FF8CFF},
  {"terminal.light_yellow",  0xF0FF80FF},
  {"terminal.light_blue",    0x70CFF0FF},
  {"terminal.light_cyan",    0x80FFDDFF},
  {"terminal.light_magenta", 0xD0B0FFFF},
  {"terminal.light_white",   0xEAFFEEFF},

  {"editor.scope.keyword",   0x00FF66FF},
  {"editor.scope.function",  0xB6FF6AFF},
  {"editor.scope.type",      0x4FE0B0FF},
  {"editor.scope.constant",  0xE0FF70FF},
  {"editor.scope.string",    0xC8E070FF},
  {"editor.scope.variable",  0x8CEB9EFF},
  {"editor.scope.comment",   0x3F8A50FF},
  {"editor.scope.tag",       0x00FF66FF},
  {"editor.scope.tag.error", 0xFF5555FF},
  {"editor.scope.attribute", 0x4FE0B0FF},
  {"editor.scope.punctuation.bracket",   0x5FB873FF},
  {"editor.scope.punctuation.delimiter", 0x4C9960FF},
  {"editor.scope.punctuation.special",   0x00FF66FF},
  {"editor.scope.string.escape",  0xF0FF80FF},
  {"editor.scope.text.title",     0xB6FF6AFF},
  {"editor.scope.text.literal",   0xC8E070FF},
  {"editor.scope.text.uri",       0x5FD0E0FF},
  {"editor.scope.text.reference", 0x5FD0E0FF},
  {"editor.scope.text.emphasis",  0xD7E05AFF},
  {"editor.scope.text.strong",    0xEAFFEEFF},
  {"editor.scope.diff.plus",      0x33FF66FF},
  {"editor.scope.diff.minus",     0xFF7777FF},
  {"editor.scope.diff.delta",     0xE0C060FF},
  {"editor.scope.macro",          0x80FFDDFF},
  {"editor.scope.parameter",      0xA8D8A0FF},
  {"editor.scope.property",       0x6FD8A8FF},
  {"editor.scope.enumMember",     0xE0FF70FF},
  {"editor.scope.namespace",      0x4FE0B0FF},
  {"editor.scope.number",         0xE0FF70FF},
  {"editor.scope.operator",       0x8CEB9EFF},
  {"editor.inlay_hint.text",       0x4C9960FF},
  {"editor.inlay_hint.background", 0x0D260D88},
  {"editor.spellcheck.underline",  0x5FD0E0DD},

  {"editor.gutter.border",    0x15401CFF},
  {"editor.gutter.text",      0x3F8A50FF},
  {"editor.cursor",           0x66FF8CFF},
  {"editor.cursor_unfocused", 0x1F5C2AFF},
  {"editor.background",       0x030A04FF},
  {"editor.current_line",     0x0A1F0DFF},
  {"editor.line_highlight",   0x14662AFF},
  {"editor.symbol_highlight",       0x33FF6626},
  {"editor.symbol_highlight.write", 0xE0C06040},
  {"editor.text",             0x8CEB9EFF},
  {"editor.scrollbar.track",  0x33FF6618},
  {"editor.scrollbar.thumb",  0x33FF6666},
};

static auto _ThemePalette(std::string_view name) -> std::unordered_map<std::string, Rgba>
{
  std::unordered_map<std::string, Rgba> palette;
  if (name == "light") {
    for (auto &[key, color] : _LIGHT_PALETTE) palette[key] = color;
  } else if (name == "hacker") {
    for (auto &[key, color] : _HACKER_PALETTE) palette[key] = color;
  } else {
    for (auto &[key, color] : _DARK_PALETTE) palette[key] = color;
  }
  return palette;
}

auto Config::ThemeColors(std::string_view theme) -> std::unordered_map<std::string, Rgba>
{
  return _ThemePalette(theme);
}

// Colors the themes had before their palettes were complete, where they
// differ from the palettes now.
static const std::pair<const char *, Rgba> _OLD_THEME_COLORS[] = {
  {"ui.text",       0xFFFFFFFF}, // dark
  {"ui.background", 0xE0E0E0FF}, // light
};

// Whether a [colors] entry is one of the themes' own colors: configs saved
// before [colors] held only changes have every color of the theme then on
// in it, and those mustn't pin that theme's colors on the other one. That
// Save also wrote see-through colors without their alpha: a solid color
// matching a see-through one of the theme's is that one.
static auto _IsThemeColor(const std::string &key, Rgba color) -> bool
{
  for (const char *name : {"dark", "light"}) {
    auto palette = _ThemePalette(name);
    auto it = palette.find(key);
    if (it == palette.end()) continue;
    if (it->second == color) return true;
    if ((color & 0xFF) == 0xFF && (it->second | 0xFF) == color) return true;
  }
  for (auto &[old_key, old_color] : _OLD_THEME_COLORS) {
    if (key == old_key && color == old_color) return true;
  }
  return false;
}

// A [styles] value: space/comma-separated "bold" and/or "italic" (order free),
// or "regular"/"normal"/"none"/"" for neither. Returns the SegStyleBits, or
// nullopt on an unknown word.
static auto _ParseFontStyle(std::string_view s) -> std::optional<U8>
{
  U8 bits = 0;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && (s[i] == ' ' || s[i] == ',' || s[i] == '\t')) i++;
    size_t start = i;
    while (i < s.size() && s[i] != ' ' && s[i] != ',' && s[i] != '\t') i++;
    std::string_view tok = s.substr(start, i - start);
    if (tok.empty()) continue;
    if (tok == "bold") bits |= kSegStyleBold;
    else if (tok == "italic") bits |= kSegStyleItalic;
    else if (tok == "regular" || tok == "normal" || tok == "none") { /* no bits */ }
    else return std::nullopt;
  }
  return bits;
}

// The [styles] value for a SegStyleBits byte (inverse of _ParseFontStyle).
static auto _FontStyleString(U8 bits) -> std::string
{
  std::string out;
  if (bits & kSegStyleBold) out += "bold";
  if (bits & kSegStyleItalic) { if (!out.empty()) out += " "; out += "italic"; }
  return out.empty() ? "regular" : out;
}

// Whether `table` has `key`, whatever its type: a setting given with the
// wrong type is an error, one left out isn't.
static auto _HasKey(const toml_table_t *table, const char *key) -> bool
{
  for (int i = 0; i < toml_table_len(table); i++) {
    int len = 0;
    const char *k = toml_table_key(table, i, &len);
    if (k && std::string_view(k, len) == key) return true;
  }
  return false;
}

// The number at `key`: a float, or an integer (`ui_scale = 2` by hand).
static auto _TomlNumber(const toml_table_t *table, const char *key) -> std::optional<double>
{
  toml_value_t d = toml_table_double(table, key);
  if (d.ok) return d.u.d;
  toml_value_t i = toml_table_int(table, key);
  if (i.ok) return (double)i.u.i;
  return std::nullopt;
}

// A TOML basic string: quoted, with quotes and backslashes (Windows paths)
// escaped, and control characters too: a basic string can't hold a line
// break, and one written as it is (an agent template is a whole prompt) left
// a file that didn't load at all.
static auto _TomlString(std::string_view text) -> std::string
{
  std::string out = "\"";
  for (char c : text) {
    switch (c) {
    case '"':  out += "\\\""; break;
    case '\\': out += "\\\\"; break;
    case '\n': out += "\\n"; break;
    case '\t': out += "\\t"; break;
    case '\r': out += "\\r"; break;
    default:
      if ((unsigned char)c < 0x20 || c == 0x7F) {
        char buf[8];
        snprintf(buf, sizeof buf, "\\u%04X", (unsigned)(unsigned char)c);
        out += buf;
      } else {
        out += c;
      }
    }
  }
  return out + "\"";
}

// A TOML float: "%g" alone writes 1.0 as "1", which reads back as an integer.
static auto _TomlFloat(double value) -> std::string
{
  char buf[32];
  snprintf(buf, sizeof buf, "%g", value);
  std::string out = buf;
  if (out.find_first_of(".en") == std::string::npos) out += ".0";
  return out;
}

// "%g" of a float without float noise (1.1f prints as 1.1).
static auto _ShortNumber(double value) -> std::string
{
  char buf[32];
  snprintf(buf, sizeof buf, "%g", value);
  return buf;
}

// ---------------------------------------------------------------- field table
//
// One `Key` row per setting says how it is read, written and checked:
// Load, Save and ClampToValid all walk the same rows, so a setting can't be
// saved without being loaded. What isn't a plain value stays code beside the
// tables: [keybindings] and [colors] (maps of any names) and [lsp.<name>]
// (an array of tables, whose own fields are a table of rows again).

// The tables leave most of an Options out.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"

namespace ConfigFields {

using Strings = std::vector<std::string>;
using Choices = std::span<const char *const>;

// What a key's table is called in the messages, and what a list says when an
// item isn't a string ("[lsp.<name>]" says "strings").
struct Context
{
  std::string prefix;
  const char *array_error = "expected string in ";
};

struct Options
{
  // A value of the wrong type is an error on load (else it is ignored, and
  // the setting keeps its value).
  bool strict = false;
  // What "invalid value for <key>" adds: the values that would do.
  const char *hint = "";
  // The range Validate holds numbers to (the nearest end, or the default for
  // NaN), as "(low, high)".
  std::optional<std::pair<double, double>> range;
  // The values a string may be: an unknown one is an error on load
  // (`choices_on_load`) and/or goes back to the default in Validate.
  Choices choices;
  bool choices_on_load = false;
  bool choices_on_validate = false;
};

// A scalar of the file at `key` into `out`; false when there is none of the
// type (or, for an unsigned, it is negative).
static auto Read(const toml_table_t *table, const char *key, bool &out) -> bool
{
  toml_value_t value = toml_table_bool(table, key);
  if (value.ok) out = value.u.b;
  return value.ok;
}
static auto Read(const toml_table_t *table, const char *key, std::optional<bool> &out) -> bool
{
  bool value = false;
  if (!Read(table, key, value)) return false;
  out = value;
  return true;
}
static auto Read(const toml_table_t *table, const char *key, F32 &out) -> bool
{
  std::optional<double> number = _TomlNumber(table, key);
  if (number) out = (F32)*number;
  return number.has_value();
}
static auto Read(const toml_table_t *table, const char *key, std::string &out) -> bool
{
  std::optional<std::string> text = TomlString(table, key);
  if (text) out = *text;
  return text.has_value();
}
template <std::integral T>
static auto Read(const toml_table_t *table, const char *key, T &out) -> bool
{
  toml_value_t value = toml_table_int(table, key);
  if (!value.ok || (std::is_unsigned_v<T> && value.u.i < 0)) return false;
  out = (T)value.u.i;
  return true;
}

// How a value is written.
static auto Text(bool value) -> std::string { return value ? "true" : "false"; }
static auto Text(const std::optional<bool> &value) -> std::string { return Text(value.value_or(false)); }
static auto Text(F32 value) -> std::string { return _TomlFloat(value); }
static auto Text(const std::string &value) -> std::string { return _TomlString(value); }
static auto Text(const Strings &items) -> std::string
{
  std::string out = "[";
  for (size_t i = 0; i < items.size(); i++) out += (i ? ", " : "") + _TomlString(items[i]);
  return out + "]";
}
template <std::integral T>
static auto Text(T value) -> std::string { return std::to_string(value); }

// One setting of `Root` (Config, or a table inside it): its key, where it lives
// in the struct, and how it differs from a plain value of its type.
template <class Root, class T>
struct Key
{
  using LoadFn = std::optional<Config::Error> (*)(const toml_table_t *table, const char *key, T &out);
  using CheckFn = std::optional<Config::Error> (*)(T &value, const T &fallback);

  const char *name;
  const T &(*get)(const Root &);
  T &(*set)(Root &);
  Options options;
  // Replaces the plain read, for a value that is more than its type
  // (`key` is the setting's, without a table prefix).
  LoadFn load;
  // Checked by Validate after the range and choices: moves a bad value to
  // `fallback` (Config's own default) and says what it did.
  CheckFn check;

  // `access` is `FIELD(...)`: one generic lambda, as the const and the mutable way in.
  template <class Access>
  Key(const char *key, Access, Options opts = {}, LoadFn load_fn = nullptr, CheckFn check_fn = nullptr)
    : name(key),
      // Not get(access): clang can't deduce a generic lambda's `auto &` return
      // when converting it to a function pointer (GCC can). Access is
      // captureless, so it can be made where it's needed (C++20).
      get([](const Root &root) -> const T & { return Access{}(root); }),
      set([](Root &root) -> T & { return Access{}(root); }),
      options(opts), load(load_fn), check(check_fn) {}

  auto Load(const toml_table_t *table, Root &root, const Context &context) const -> std::optional<Config::Error>
  {
    T &out = set(root);
    if (load) return load(table, name, out);
    std::string full = context.prefix + name;
    if constexpr (std::is_same_v<T, Strings>) {
      // An array replaces the list; a bad item is an error even when not strict.
      toml_array_t *array = toml_table_array(table, name);
      if (!array) return std::nullopt;
      out.clear();
      for (int i = 0; i < toml_array_len(array); i++) {
        std::optional<std::string> item = TomlString(array, i);
        if (!item) return context.array_error + full;
        out.push_back(*item);
      }
      return std::nullopt;
    } else {
      std::string invalid = "invalid value for " + full + options.hint;
      T value = out;
      if (!Read(table, name, value)) {
        if (options.strict && _HasKey(table, name)) return invalid;
        return std::nullopt;
      }
      if constexpr (std::is_same_v<T, std::string>) {
        if (options.choices_on_load && std::find(options.choices.begin(), options.choices.end(), value) == options.choices.end()) {
          return invalid;
        }
      }
      out = value;
      return std::nullopt;
    }
  }

  // `name = value` when the value isn't `base`'s.
  void Save(const Root &root, const Root &base, std::string &out) const
  {
    const T &value = get(root);
    if (value == get(base)) return;
    if constexpr (std::is_same_v<T, std::optional<bool>>) {
      if (!value) return;
    }
    out += std::string(name) + " = " + Text(value) + "\n";
  }

  void Validate(Root &root, const Root &defaults, const std::string &prefix, std::vector<Config::Error> &problems) const
  {
    T &value = set(root);
    const T &fallback = get(defaults);
    std::string full = prefix + name;
    if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) {
      if (options.range) {
        auto [lo, hi] = *options.range;
        if (!(value >= (T)lo && value <= (T)hi)) {
          T was = value;
          if constexpr (std::is_floating_point_v<T>) {
            value = std::isnan(was) ? fallback : was < (T)lo ? (T)lo : (T)hi;
          } else {
            value = was < (T)lo ? (T)lo : (T)hi;
          }
          problems.push_back(full + " must be between " + _ShortNumber(lo) + " and " + _ShortNumber(hi) +
                             " (was " + _ShortNumber(was) + ", using " + _ShortNumber(value) + ")");
        }
      }
    }
    if constexpr (std::is_same_v<T, std::string>) {
      if (options.choices_on_validate &&
          std::find(options.choices.begin(), options.choices.end(), value) == options.choices.end()) {
        std::string list;
        size_t i = 0;
        for (const char *c : options.choices) {
          list += (i == 0 ? "\"" : i + 1 == options.choices.size() ? " or \"" : ", \"") + std::string(c) + "\"";
          i++;
        }
        problems.push_back(full + " must be " + list + " (was \"" + value + "\", using \"" + fallback + "\")");
        value = fallback;
      }
    }
    if (check) {
      if (std::optional<Config::Error> problem = check(value, fallback)) problems.push_back(*problem);
    }
  }
};

// A struct member reached from its Root: `FIELD(c.editor.tab_size)`.
#define FIELD(path) [](auto &c) -> auto & { return path; }

static constexpr const char *COPY_ON_SELECT[] = {"off", "clipboard", "primary"};
static constexpr const char *CURSOR_STYLES[] = {"block", "bar", "underline"};
static constexpr const char *OPTION_AS_ALT[] = {"none", "left", "right", "both"};
static constexpr const char *SIDEBAR_SIDES[] = {"left", "right"};
static constexpr const char *AUTOSAVE_MODES[] = {"off", "after_delay", "on_focus_change"};
static constexpr const char *MERGE_METHODS[] = {"squash", "merge", "rebase"};

static const Options BOOL_VALUE = {.strict = true, .hint = " (true or false)"};

// The saved rows, in the order Save writes them.
static auto TopRows()
{
  using C = Config;
  return std::tuple{
    Key<C, std::string>{"theme", FIELD(c.theme)},
    // Only the name: [keybindings] already holds the bindings, and applying the
    // preset again would throw away the user's changes to them.
    Key<C, std::string>{"keymap_preset", FIELD(c.keymap_preset)},
    Key<C, F32>{"ui_scale", FIELD(c.ui_scale), {.range = std::pair{0.25, 5.0}}},
    Key<C, Strings>{"terminal_cmd", FIELD(c.terminal_cmd)},
    Key<C, std::string>{"terminal_copy_on_select", FIELD(c.terminal_copy_on_select),
      {.strict = true, .hint = " (off, clipboard or primary)", .choices = COPY_ON_SELECT,
       .choices_on_load = true, .choices_on_validate = true}},
    Key<C, std::string>{"terminal_font", FIELD(c.terminal_font), {.strict = true}},
    Key<C, F32>{"terminal_font_size", FIELD(c.terminal_font_size),
      {.strict = true, .range = std::pair{(double)C::TERMINAL_FONT_SIZE_MIN, (double)C::TERMINAL_FONT_SIZE_MAX}}},
    Key<C, F32>{"terminal_line_height", FIELD(c.terminal_line_height),
      {.strict = true, .range = std::pair{(double)C::TERMINAL_LINE_HEIGHT_MIN, (double)C::TERMINAL_LINE_HEIGHT_MAX}}},
    Key<C, F32>{"terminal_padding", FIELD(c.terminal_padding),
      {.strict = true, .range = std::pair{0.0, (double)C::TERMINAL_PADDING_MAX}}},
    Key<C, F32>{"terminal_letter_spacing", FIELD(c.terminal_letter_spacing),
      {.strict = true, .range = std::pair{(double)C::TERMINAL_LETTER_SPACING_MIN, (double)C::TERMINAL_LETTER_SPACING_MAX}}},
    Key<C, bool>{"terminal_bold_is_bright", FIELD(c.terminal_bold_is_bright), BOOL_VALUE},
    // A custom read: a number (a float is cut) kept to what an I32 can
    // sensibly hold; Validate holds it to 0..TERMINAL_SCROLLBACK_MAX.
    Key<C, I32>{"terminal_scrollback", FIELD(c.terminal_scrollback),
      {.strict = true, .range = std::pair{0.0, (double)C::TERMINAL_SCROLLBACK_MAX}},
      [](const toml_table_t *table, const char *key, I32 &out) -> std::optional<Config::Error> {
        if (std::optional<double> lines = _TomlNumber(table, key)) {
          out = (I32)std::clamp(*lines, -1.0, 1e9);
        } else if (_HasKey(table, key)) {
          return "invalid value for " + std::string(key);
        }
        return std::nullopt;
      }},
    // Strings Validate checks (a choice made unknown by a later version goes
    // back to the default there, not an error on load).
    Key<C, std::string>{"terminal_cursor_style", FIELD(c.terminal_cursor_style),
      {.strict = true, .choices = CURSOR_STYLES, .choices_on_validate = true}},
    Key<C, bool>{"terminal_cursor_blink", FIELD(c.terminal_cursor_blink), BOOL_VALUE},
    Key<C, std::string>{"terminal_theme", FIELD(c.terminal_theme), {.strict = true}, nullptr,
      [](std::string &value, const std::string &fallback) -> std::optional<Config::Error> {
        bool known = value.empty();
        for (const TerminalTheme &preset : TerminalThemes()) known = known || value == preset.id;
        if (known) return std::nullopt;
        std::string problem = "terminal_theme must be empty or the name of a preset (was \"" + value + "\", using the theme's colours)";
        value = fallback;
        return problem;
      }},
    Key<C, std::string>{"terminal_option_as_alt", FIELD(c.terminal_option_as_alt),
      {.strict = true, .choices = OPTION_AS_ALT, .choices_on_validate = true}},
    Key<C, std::string>{"terminal_word_delimiters", FIELD(c.terminal_word_delimiters), {.strict = true}},
    Key<C, bool>{"agent_enabled", FIELD(c.agent_enabled)},
    Key<C, bool>{"agent_review_after_turn", FIELD(c.agent_review_after_turn)},
    Key<C, bool>{"claude_bridge", FIELD(c.claude_bridge)},
    Key<C, Strings>{"agent_cmd", FIELD(c.agent_cmd)},
    Key<C, std::string>{"claude_acp_package", FIELD(c.claude_acp_package)},
    Key<C, Strings>{"agent_templates", FIELD(c.agent_templates)},
    Key<C, std::string>{"font_ui", FIELD(c.font_ui), {.strict = true}},
    Key<C, std::string>{"font_code", FIELD(c.font_code), {.strict = true}},
    Key<C, std::string>{"font_ui_bold", FIELD(c.font_ui_bold), {.strict = true}},
    Key<C, std::string>{"font_ui_italic", FIELD(c.font_ui_italic), {.strict = true}},
    Key<C, Strings>{"font_fallback", FIELD(c.font_fallback)},
    Key<C, bool>{"vim_mode", FIELD(c.vim_mode)},
    Key<C, std::string>{"sidebar_side", FIELD(c.sidebar_side),
      {.strict = true, .hint = " (left or right)", .choices = SIDEBAR_SIDES, .choices_on_load = true}},
    Key<C, Strings>{"sidebar_hidden", FIELD(c.sidebar_hidden)},
    Key<C, Strings>{"sidebar_order", FIELD(c.sidebar_order)},
    Key<C, Strings>{"extensions_enabled", FIELD(c.extensions_enabled)},
    Key<C, Strings>{"extensions_disabled", FIELD(c.extensions_disabled)},
  };
}

// [debug]
static auto DebugRows()
{
  return std::tuple{Key<Config, Strings>{"enabled_contexts", FIELD(c.enabled_contexts)}};
}

// [editor]
static auto EditorRows()
{
  using E = EditorConfig;
  return std::tuple{
    Key<E, bool>{"word_wrap", FIELD(c.word_wrap)},
    Key<E, bool>{"auto_close_pairs", FIELD(c.auto_close_pairs)},
    Key<E, bool>{"show_whitespace", FIELD(c.show_whitespace)},
    Key<E, bool>{"indent_guides", FIELD(c.indent_guides)},
    Key<E, bool>{"spellcheck", FIELD(c.spellcheck)},
    Key<E, bool>{"line_numbers", FIELD(c.line_numbers)},
    Key<E, bool>{"minimap", FIELD(c.minimap)},
    Key<E, bool>{"sticky_scroll", FIELD(c.sticky_scroll)},
    Key<E, bool>{"breadcrumbs", FIELD(c.breadcrumbs)},
    Key<E, bool>{"font_ligatures", FIELD(c.font_ligatures)},
    Key<E, int>{"tab_size", FIELD(c.tab_size), {.range = std::pair{1.0, 8.0}}},
    Key<E, bool>{"format_on_save", FIELD(c.format_on_save)},
    Key<E, bool>{"trim_trailing_whitespace", FIELD(c.trim_trailing_whitespace)},
    Key<E, bool>{"insert_final_newline", FIELD(c.insert_final_newline)},
    Key<E, std::string>{"autosave", FIELD(c.autosave), {.choices = AUTOSAVE_MODES, .choices_on_validate = true}},
    Key<E, int>{"autosave_delay_ms", FIELD(c.autosave_delay_ms), {.range = std::pair{100.0, 600000.0}}},
    Key<E, U64>{"large_file_threshold", FIELD(c.large_file_threshold)},
    Key<E, Strings>{"file_exclude", FIELD(c.file_exclude)},
  };
}

// [pr]
static auto PrRows()
{
  using P = PrConfig;
  return std::tuple{
    Key<P, std::string>{"gh_path", FIELD(c.gh_path), {}, nullptr,
      [](std::string &value, const std::string &fallback) -> std::optional<Config::Error> {
        if (!value.empty()) return std::nullopt;
        value = fallback;
        return "pr.gh_path must not be empty (using \"" + fallback + "\")";
      }},
    Key<P, std::string>{"merge_method", FIELD(c.merge_method), {.choices = MERGE_METHODS, .choices_on_validate = true}},
    Key<P, int>{"poll_timeout_s", FIELD(c.poll_timeout_s), {.range = std::pair{10.0, 3600.0}}},
  };
}

// [llm]
static auto LlmRows()
{
  using L = LlmConfig;
  return std::tuple{
    Key<L, bool>{"enabled", FIELD(c.enabled)},
    Key<L, std::string>{"provider", FIELD(c.provider)},
    Key<L, std::string>{"endpoint", FIELD(c.endpoint)},
    Key<L, std::string>{"model", FIELD(c.model)},
    Key<L, std::string>{"api_key", FIELD(c.api_key)},
    Key<L, int>{"debounce_ms", FIELD(c.debounce_ms)},
    Key<L, int>{"max_tokens", FIELD(c.max_tokens), {.range = std::pair{1.0, 8192.0}}},
    Key<L, F32>{"temperature", FIELD(c.temperature), {.range = std::pair{0.0, 2.0}}},
  };
}

// One [lsp.<name>]; the name is the table's.
static auto LspRows()
{
  using S = LspServerConfig;
  return std::tuple{
    Key<S, bool>{"enabled", FIELD(c.enabled)},
    Key<S, Strings>{"command", FIELD(c.command)},
    Key<S, Strings>{"extensions", FIELD(c.extensions)},
    Key<S, Strings>{"root_markers", FIELD(c.root_markers)},
    Key<S, std::string>{"language_id", FIELD(c.language_id)},
    Key<S, std::optional<bool>>{"format_on_save", FIELD(c.format_on_save)},
  };
}

#undef FIELD

// The rows of one table, each loading into `root`; the first error stops.
template <class Root, class Rows>
static auto LoadRows(const Rows &rows, const toml_table_t *table, Root &root, const Context &context)
  -> std::optional<Config::Error>
{
  std::optional<Config::Error> error;
  std::apply([&](const auto &...key) { ((error ? void() : void(error = key.Load(table, root, context))), ...); }, rows);
  return error;
}

// The lines of the rows whose value isn't `base`'s.
template <class Root, class Rows>
static auto SaveRows(const Rows &rows, const Root &root, const Root &base) -> std::string
{
  std::string out;
  std::apply([&](const auto &...key) { (key.Save(root, base, out), ...); }, rows);
  return out;
}

template <class Root, class Rows>
static void ValidateRows(const Rows &rows, Root &root, const Root &defaults, const std::string &prefix,
                         std::vector<Config::Error> &problems)
{
  std::apply([&](const auto &...key) { (key.Validate(root, defaults, prefix, problems), ...); }, rows);
}

} // namespace ConfigFields

#pragma GCC diagnostic pop

auto Config::Load(std::string_view path) -> std::variant<Config, Error>
{
  Config result;
  if (std::optional<Error> error = LoadOver(result, path)) {
    return *error;
  }
  result.SetTheme(result.theme);
  return result;
}

auto Config::LoadOver(Config &into, std::string_view path) -> std::optional<Error>
{
  using namespace ConfigFields;
  Doctor::LogInfo("Loading config from: %.*s\n", (int)path.size(), path.data());

  auto file = FS::ReadRawFileString(path);
  if (!file.has_value()) {
    return "couldn't open "+std::string(path);
  }

  char errbuf[1024];
  std::string file_copy = *file;
  TomlDoc doc(toml_parse(file_copy.data(), errbuf, sizeof errbuf));
  toml_table_t *toml = doc.table;

  if (toml == nullptr) {
    return "toml error "+std::string(errbuf);
  }

  if (std::optional<Error> error = LoadRows(TopRows(), toml, into, {})) return error;

  if (toml_table_t *table = toml_table_table(toml, "debug")) {
    if (std::optional<Error> error = LoadRows(DebugRows(), table, into, {.prefix = "debug."})) return error;
  }
  if (toml_table_t *table = toml_table_table(toml, "editor")) {
    if (std::optional<Error> error = LoadRows(EditorRows(), table, into.editor, {.prefix = "editor."})) return error;
  }
  if (toml_table_t *table = toml_table_table(toml, "pr")) {
    if (std::optional<Error> error = LoadRows(PrRows(), table, into.pr, {.prefix = "pr."})) return error;
  }
  if (toml_table_t *table = toml_table_table(toml, "llm")) {
    if (std::optional<Error> error = LoadRows(LlmRows(), table, into.llm, {.prefix = "llm."})) return error;
  }

  // [lsp.<name>]: each one a server, whose settings go over the one of the
  // same name already there.
  if (toml_table_t *lsp = toml_table_table(toml, "lsp")) {
    for (int i = 0; i < toml_table_len(lsp); i++) {
      int key_len = 0;
      const char *key = toml_table_key(lsp, i, &key_len);
      toml_table_t *table = key ? toml_table_table(lsp, key) : nullptr;
      if (!table) {
        return "expected a table in [lsp]";
      }
      std::string name(key, key_len);
      auto it = std::find_if(into.lsp.begin(), into.lsp.end(), [&](const LspServerConfig &s) { return s.name == name; });
      LspServerConfig &server = it != into.lsp.end() ? *it : into.lsp.emplace_back();
      server.name = name;
      if (std::optional<Error> error = LoadRows(LspRows(), table, server,
                                                {.prefix = "lsp." + name + ".", .array_error = "expected strings in "})) {
        return error;
      }
    }
  }

  toml_table_t *kb_tab = toml_table_table(toml, "keybindings");
  if (kb_tab) {
    for (I64 i = 0; i < kb_tab->nkval; i++) {
      int keylen;
      const char *key = toml_table_key(kb_tab, i, &keylen);
      if (std::optional<std::string> val = TomlString(kb_tab, key)) {
        into.keybindings[key] = *val;
      }
    }
  }

  toml_table_t *styles_table = toml_table_table(toml, "styles");
  for (I64 i=0; styles_table && i<styles_table->nkval; i++) {
    int keylen;
    const char *key = toml_table_key(styles_table, i, &keylen);

    std::optional<std::string> string = TomlString(styles_table, key);
    if (!string) {
      return "invalid style entry "+std::string(key);
    }

    std::optional<U8> bits = _ParseFontStyle(*string);
    if (!bits.has_value()) {
      return "invalid style value: "+std::string(key)+"="+*string;
    }

    into.style_overrides[key] = *bits;
  }

  toml_table_t *colors_table = toml_table_table(toml, "colors");
  for (I64 i=0; colors_table && i<colors_table->nkval; i++) {
    int keylen;
    const char *key = toml_table_key(colors_table, i, &keylen);

    std::optional<std::string> string = TomlString(colors_table, key);
    if (!string) {
      return "invalid color entry "+std::string(key);
    }

    std::optional<Rgba> color = ParseHex(*string);
    if (!color.has_value()) {
      return "invalid color value: "+std::string(key)+"="+*string;
    }

    if (!_IsThemeColor(key, *color)) {
      into.color_overrides[key] = *color;
    }
  }

  return std::nullopt;
}

auto TerminalThemes() -> const std::vector<TerminalTheme> &
{
  // background, default, the 8 colours, their 8 bright versions, selection
  // background and foreground: each palette as its authors publish it.
  auto palette = [](const char *id, const char *name, std::initializer_list<Rgba> c) {
    static constexpr const char *KEYS[] = {
      "terminal.background", "terminal.default",
      "terminal.black", "terminal.red", "terminal.green", "terminal.yellow",
      "terminal.blue", "terminal.magenta", "terminal.cyan", "terminal.white",
      "terminal.light_black", "terminal.light_red", "terminal.light_green", "terminal.light_yellow",
      "terminal.light_blue", "terminal.light_magenta", "terminal.light_cyan", "terminal.light_white",
      "terminal.selection_background", "terminal.selection_foreground",
    };
    TerminalTheme theme{id, name, {}};
    size_t i = 0;
    for (Rgba color : c) theme.colors.push_back({KEYS[i++], color});
    return theme;
  };
  static const std::vector<TerminalTheme> themes = {
    palette("solarized-dark", "Solarized Dark", {
      0x002B36FF, 0x839496FF,
      0x073642FF, 0xDC322FFF, 0x859900FF, 0xB58900FF, 0x268BD2FF, 0xD33682FF, 0x2AA198FF, 0xEEE8D5FF,
      0x002B36FF, 0xCB4B16FF, 0x586E75FF, 0x657B83FF, 0x839496FF, 0x6C71C4FF, 0x93A1A1FF, 0xFDF6E3FF,
      0x073642FF, 0x93A1A1FF}),
    palette("solarized-light", "Solarized Light", {
      0xFDF6E3FF, 0x657B83FF,
      0x073642FF, 0xDC322FFF, 0x859900FF, 0xB58900FF, 0x268BD2FF, 0xD33682FF, 0x2AA198FF, 0xEEE8D5FF,
      0x002B36FF, 0xCB4B16FF, 0x586E75FF, 0x657B83FF, 0x839496FF, 0x6C71C4FF, 0x93A1A1FF, 0xFDF6E3FF,
      0xEEE8D5FF, 0x586E75FF}),
    palette("gruvbox-dark", "Gruvbox Dark", {
      0x282828FF, 0xEBDBB2FF,
      0x282828FF, 0xCC241DFF, 0x98971AFF, 0xD79921FF, 0x458588FF, 0xB16286FF, 0x689D6AFF, 0xA89984FF,
      0x928374FF, 0xFB4934FF, 0xB8BB26FF, 0xFABD2FFF, 0x83A598FF, 0xD3869BFF, 0x8EC07CFF, 0xEBDBB2FF,
      0x504945FF, 0xEBDBB2FF}),
    palette("dracula", "Dracula", {
      0x282A36FF, 0xF8F8F2FF,
      0x21222CFF, 0xFF5555FF, 0x50FA7BFF, 0xF1FA8CFF, 0xBD93F9FF, 0xFF79C6FF, 0x8BE9FDFF, 0xF8F8F2FF,
      0x6272A4FF, 0xFF6E6EFF, 0x69FF94FF, 0xFFFFA5FF, 0xD6ACFFFF, 0xFF92DFFF, 0xA4FFFFFF, 0xFFFFFFFF,
      0x44475AFF, 0xF8F8F2FF}),
    palette("nord", "Nord", {
      0x2E3440FF, 0xD8DEE9FF,
      0x3B4252FF, 0xBF616AFF, 0xA3BE8CFF, 0xEBCB8BFF, 0x81A1C1FF, 0xB48EADFF, 0x88C0D0FF, 0xE5E9F0FF,
      0x4C566AFF, 0xBF616AFF, 0xA3BE8CFF, 0xEBCB8BFF, 0x81A1C1FF, 0xB48EADFF, 0x8FBCBBFF, 0xECEFF4FF,
      0x434C5EFF, 0xD8DEE9FF}),
  };
  return themes;
}

auto Config::GetTermColorscheme() -> std::variant<TermColorscheme, Error>
{
  // The theme's colours, then the preset's, then [colors] over both.
  const TerminalTheme *preset = nullptr;
  for (const TerminalTheme &candidate : TerminalThemes()) {
    if (candidate.id == this->terminal_theme) preset = &candidate;
  }
  auto lookup = [&](const std::string &k) -> std::optional<Rgba> {
    if (auto it = this->color_overrides.find(k); it != this->color_overrides.end()) return it->second;
    if (preset) {
      for (const auto &[key, color] : preset->colors) {
        if (key == k) return color;
      }
    }
    if (auto it = this->colorscheme.find(k); it != this->colorscheme.end()) return it->second;
    return std::nullopt;
  };
  std::vector<std::string> missing;
  auto add = [&](std::string k)->Rgba{
    if (std::optional<Rgba> color = lookup(k)) return *color;
    missing.push_back(k);
    return 0;
  };

  TermColorscheme result = {};
  result.background = add("terminal.background");
  result.default_text = add("terminal.default");
  result.dark[0] = add("terminal.black");
  result.dark[1] = add("terminal.red");
  result.dark[2] = add("terminal.green");
  result.dark[3] = add("terminal.yellow");
  result.dark[4] = add("terminal.blue");
  // In TermColor::Kind's order (SGR 30-37): magenta before cyan.
  result.dark[5] = add("terminal.magenta");
  result.dark[6] = add("terminal.cyan");
  result.dark[7] = add("terminal.white");

  result.light[0] = add("terminal.light_black");
  result.light[1] = add("terminal.light_red");
  result.light[2] = add("terminal.light_green");
  result.light[3] = add("terminal.light_yellow");
  result.light[4] = add("terminal.light_blue");
  result.light[5] = add("terminal.light_magenta");
  result.light[6] = add("terminal.light_cyan");
  result.light[7] = add("terminal.light_white");

  result.selection_bg = lookup("terminal.selection_background").value_or(result.default_text);
  result.selection_fg = lookup("terminal.selection_foreground").value_or(result.background);

  if (missing.size() > 0) {
    std::string error = "missing keys: ";
    for (auto &k : missing) {
      error += k+", ";
    }
    return error;
  }

  return result;
}


auto Config::GetHighlightScopes() -> HighlightScopes
{
  HighlightScopes result;
  
  for (auto [k, v] : this->colorscheme) {
    result.Register(k, {.color = v});
  }

  // Weight/shape overrides from [styles], a second axis beyond color.
  for (const auto &[k, bits] : this->style_overrides) {
    result.SetStyle(k, bits & kSegStyleBold, bits & kSegStyleItalic);
  }

  return result;
}

auto Config::Save(std::string_view path) const -> bool
{
  return Save(path, Config{});
}

auto Config::Save(std::string_view path, const Config &defaults) const -> bool
{
  using namespace ConfigFields;
  auto hex = [](Rgba c) {
    char buf[16];
    if ((c & 0xFF) == 0xFF) snprintf(buf, sizeof(buf), "#%06X", c >> 8);
    else snprintf(buf, sizeof(buf), "#%08X", c);
    return std::string(buf);
  };
  // A [table] with its lines, left out when it has none.
  auto table = [](std::string &out, const std::string &name, const std::string &lines) {
    if (!lines.empty()) out += "\n[" + name + "]\n" + lines;
  };

  std::string toml =
    "# Your Redactor settings: the ones changed from the defaults (the\n"
    "# redactor.toml Redactor comes with). Changing a setting in the app\n"
    "# rewrites this file.\n";

  std::string top = SaveRows(TopRows(), *this, defaults);
  if (!top.empty()) toml += "\n" + top;

  table(toml, "debug", SaveRows(DebugRows(), *this, defaults));
  table(toml, "editor", SaveRows(EditorRows(), editor, defaults.editor));
  table(toml, "pr", SaveRows(PrRows(), pr, defaults.pr));

  // Sorted, so saving twice writes the same file.
  std::string keys;
  for (const auto &[cmd, shortcut] : std::map(keybindings.begin(), keybindings.end())) {
    auto base = defaults.keybindings.find(cmd);
    if (base == defaults.keybindings.end() || base->second != shortcut) {
      keys += _TomlString(cmd) + " = " + _TomlString(shortcut) + "\n";
    }
  }
  table(toml, "keybindings", keys);

  table(toml, "llm", SaveRows(LlmRows(), llm, defaults.llm));

  // Only the colors changed from the theme's.
  std::string colors;
  for (const auto &[key, color] : std::map(color_overrides.begin(), color_overrides.end())) {
    auto base = defaults.color_overrides.find(key);
    if (base == defaults.color_overrides.end() || base->second != color) {
      colors += _TomlString(key) + " = \"" + hex(color) + "\"\n";
    }
  }
  table(toml, "colors", colors);

  // Only the scope styles changed from the defaults'.
  std::string styles;
  for (const auto &[key, bits] : std::map(style_overrides.begin(), style_overrides.end())) {
    auto base = defaults.style_overrides.find(key);
    if (base == defaults.style_overrides.end() || base->second != bits) {
      styles += _TomlString(key) + " = \"" + _FontStyleString(bits) + "\"\n";
    }
  }
  table(toml, "styles", styles);

  for (const LspServerConfig &server : lsp) {
    auto base = std::find_if(defaults.lsp.begin(), defaults.lsp.end(),
                             [&](const LspServerConfig &s) { return s.name == server.name; });
    if (base != defaults.lsp.end() && *base == server) continue;
    // What a server sets is what differs from a bare one, except `enabled`,
    // which is against the default server of the same name.
    LspServerConfig bare;
    bare.enabled = base == defaults.lsp.end() || base->enabled;
    toml += "\n[lsp." + _TomlString(server.name) + "]\n" + SaveRows(LspRows(), server, bare);
  }

  // The user's config folder may not exist yet.
  std::error_code ec;
  std::filesystem::path parent = std::filesystem::path(path).parent_path();
  if (!parent.empty()) std::filesystem::create_directories(parent, ec);
  return FS::WriteRawFile(path, std::span<U8>((U8*)toml.data(), toml.size()));
}

void Config::SetTheme(std::string_view name)
{
  this->theme = name;
  this->colorscheme = _ThemePalette(name);
  for (auto &[key, color] : this->color_overrides) {
    this->colorscheme[key] = color;
  }
  SetUiTheme(name == "light" ? UiTheme::LIGHT : name == "hacker" ? UiTheme::HACKER : UiTheme::DARK);
}

// Only what each preset changes from the commands' defaults (the "standard"
// keymap), by command id: an id no command has binds nothing (Keymap::Build
// goes by the registered commands). Plain character keys can't start a
// shortcut (they're for typing), so vim's are its Ctrl+W window commands.
void Config::ApplyKeymapPreset(const std::string &preset)
{
  this->keymap_preset = preset;
  keybindings.clear();

  if (preset == "vim") {
    keybindings["workbench.action.closeTab"] = "Ctrl+W Q";
    keybindings["workbench.action.splitEditorRight"] = "Ctrl+W V";
    keybindings["workbench.action.splitEditorDown"] = "Ctrl+W S";
    keybindings["workbench.action.closeActiveSplit"] = "Ctrl+W C";
    keybindings["workbench.action.focusNextSplit"] = "Ctrl+W W, Ctrl+W L";
    keybindings["workbench.action.focusPrevSplit"] = "Ctrl+W H";
    keybindings["workbench.action.navigateBack"] = "Ctrl+O";
    keybindings["workbench.action.openFile"] = "";
  } else if (preset == "emacs") {
    keybindings["workbench.action.toggleFuzzySwitcher"] = "Ctrl+X Ctrl+F";
    keybindings["workbench.action.saveFile"] = "Ctrl+X Ctrl+S";
    keybindings["workbench.action.commandPalette"] = "Alt+X";
    keybindings["editor.action.find"] = "Ctrl+S";
    keybindings["editor.action.replace"] = "Alt+Shift+5";
    keybindings["editor.action.undo"] = "Ctrl+/, Ctrl+Z";
    keybindings["workbench.action.closeTab"] = "Ctrl+X K";
    keybindings["workbench.action.splitEditorRight"] = "Ctrl+X 3";
    keybindings["workbench.action.splitEditorDown"] = "Ctrl+X 2";
    keybindings["workbench.action.closeActiveSplit"] = "Ctrl+X 0";
    keybindings["workbench.action.focusNextSplit"] = "Ctrl+X O";
    keybindings["workbench.action.exit"] = "Ctrl+X Ctrl+C";
    // C-j is newline-and-indent in Emacs, and M-^ joins with the line above:
    // neither is join lines, so it has no key here.
    keybindings["editor.action.joinLines"] = "";
  } else if (preset == "sublime") {
    keybindings["workbench.action.toggleSidebar"] = "Ctrl+K Ctrl+B";
    keybindings["workbench.action.splitEditorRight"] = "Alt+Shift+2";
    keybindings["workbench.action.splitEditorDown"] = "Alt+Shift+8";
    keybindings["workbench.action.gotoSymbol"] = "Ctrl+R";
    keybindings["workbench.action.showAllSymbols"] = "Ctrl+Shift+R";
    // Sublime's bookmark keys; rename gives up F2 for them (palette only).
    keybindings["editor.action.nextBookmark"] = "F2";
    keybindings["editor.action.previousBookmark"] = "Shift+F2";
    keybindings["editor.action.rename"] = "";
  }
  // "standard": the defaults
}

bool Config::Validate(std::string &out_error) const
{
  Config copy = *this;
  std::vector<Error> problems = copy.ClampToValid();
  out_error = problems.empty() ? "" : problems[0];
  return problems.empty();
}

auto Config::ClampToValid() -> std::vector<Error>
{
  using namespace ConfigFields;
  std::vector<Error> problems;
  const Config defaults;
  ValidateRows(TopRows(), *this, defaults, "", problems);
  ValidateRows(EditorRows(), editor, defaults.editor, "editor.", problems);
  ValidateRows(PrRows(), pr, defaults.pr, "pr.", problems);
  ValidateRows(LlmRows(), llm, defaults.llm, "llm.", problems);
  return problems;
}
