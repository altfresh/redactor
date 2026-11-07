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

static auto _ThemePalette(std::string_view name) -> std::unordered_map<std::string, Rgba>
{
  std::unordered_map<std::string, Rgba> palette;
  if (name == "light") {
    for (auto &[key, color] : _LIGHT_PALETTE) palette[key] = color;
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

// `out` replaced by the array of strings at `key`, if the table has one.
static auto _LoadStrings(const toml_table_t *table, const char *key, std::vector<std::string> &out,
                         const std::string &name) -> std::optional<Config::Error>
{
  toml_array_t *array = toml_table_array(table, key);
  if (!array) return std::nullopt;
  out.clear();
  for (int i = 0; i < toml_array_len(array); i++) {
    std::optional<std::string> item = TomlString(array, i);
    if (!item) {
      return "expected string in " + name;
    }
    out.push_back(*item);
  }
  return std::nullopt;
}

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

  for (auto [key, out] : {std::pair{"terminal_cmd", &into.terminal_cmd}, std::pair{"agent_cmd", &into.agent_cmd},
                          std::pair{"sidebar_hidden", &into.sidebar_hidden},
                          std::pair{"sidebar_order", &into.sidebar_order},
                          std::pair{"agent_templates", &into.agent_templates},
                          std::pair{"font_fallback", &into.font_fallback}}) {
    if (std::optional<Error> error = _LoadStrings(toml, key, *out, key)) return error;
  }

  toml_table_t *debug_table = toml_table_table(toml, "debug");
  if (debug_table != nullptr) {
    if (std::optional<Error> error = _LoadStrings(debug_table, "enabled_contexts", into.enabled_contexts,
                                                  "debug.enabled_contexts")) {
      return error;
    }
  }

  if (std::optional<std::string> theme = TomlString(toml, "theme")) {
    into.theme = *theme;
  }

  // Only the name: [keybindings] already holds the bindings, and applying the
  // preset again would throw away the user's changes to them.
  if (std::optional<std::string> preset = TomlString(toml, "keymap_preset")) {
    into.keymap_preset = *preset;
  }

  if (std::optional<std::string> package = TomlString(toml, "claude_acp_package")) {
    into.claude_acp_package = *package;
  }

  if (std::optional<double> ui_scale = _TomlNumber(toml, "ui_scale")) {
    into.ui_scale = (F32)*ui_scale;
  }

  for (auto [key, out] : {std::pair{"font_ui", &into.font_ui}, std::pair{"font_code", &into.font_code},
                          std::pair{"font_ui_bold", &into.font_ui_bold}, std::pair{"font_ui_italic", &into.font_ui_italic},
                          std::pair{"terminal_font", &into.terminal_font}}) {
    if (std::optional<std::string> font = TomlString(toml, key)) {
      *out = *font;
    } else if (_HasKey(toml, key)) {
      return "invalid value for " + std::string(key);
    }
  }

  for (auto [key, out] : {std::pair{"terminal_font_size", &into.terminal_font_size},
                          std::pair{"terminal_line_height", &into.terminal_line_height},
                          std::pair{"terminal_padding", &into.terminal_padding},
                          std::pair{"terminal_letter_spacing", &into.terminal_letter_spacing}}) {
    if (std::optional<double> number = _TomlNumber(toml, key)) {
      *out = (F32)*number;
    } else if (_HasKey(toml, key)) {
      return "invalid value for " + std::string(key);
    }
  }

  if (std::optional<double> lines = _TomlNumber(toml, "terminal_scrollback")) {
    into.terminal_scrollback = (I32)std::clamp(*lines, -1.0, 1e9);
  } else if (_HasKey(toml, "terminal_scrollback")) {
    return "invalid value for terminal_scrollback";
  }

  for (auto [key, out] : {std::pair{"terminal_bold_is_bright", &into.terminal_bold_is_bright},
                          std::pair{"terminal_cursor_blink", &into.terminal_cursor_blink}}) {
    toml_value_t value = toml_table_bool(toml, key);
    if (value.ok) {
      *out = value.u.b;
    } else if (_HasKey(toml, key)) {
      return "invalid value for " + std::string(key) + " (true or false)";
    }
  }

  // Strings checked by ClampToValid (a choice made unknown by a later
  // version goes back to the default there, not an error here).
  for (auto [key, out] : {std::pair{"terminal_cursor_style", &into.terminal_cursor_style},
                          std::pair{"terminal_theme", &into.terminal_theme},
                          std::pair{"terminal_option_as_alt", &into.terminal_option_as_alt},
                          std::pair{"terminal_word_delimiters", &into.terminal_word_delimiters}}) {
    if (std::optional<std::string> value = TomlString(toml, key)) {
      *out = *value;
    } else if (_HasKey(toml, key)) {
      return "invalid value for " + std::string(key);
    }
  }

  if (std::optional<std::string> cos = TomlString(toml, "terminal_copy_on_select")) {
    if (*cos != "off" && *cos != "clipboard" && *cos != "primary") {
      return "invalid value for terminal_copy_on_select (off, clipboard or primary)";
    }
    into.terminal_copy_on_select = *cos;
  } else if (_HasKey(toml, "terminal_copy_on_select")) {
    return "invalid value for terminal_copy_on_select (off, clipboard or primary)";
  }

  if (std::optional<std::string> side = TomlString(toml, "sidebar_side")) {
    if (*side != "left" && *side != "right") return "invalid value for sidebar_side (left or right)";
    into.sidebar_side = *side;
  } else if (_HasKey(toml, "sidebar_side")) {
    return "invalid value for sidebar_side (left or right)";
  }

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
      for (auto [field, out] : {std::pair{"command", &server.command}, std::pair{"extensions", &server.extensions},
                                std::pair{"root_markers", &server.root_markers}}) {
        if (_LoadStrings(table, field, *out, field)) {
          return "expected strings in lsp." + name + "." + field;
        }
      }
      if (std::optional<std::string> language_id = TomlString(table, "language_id")) {
        server.language_id = *language_id;
      }
      toml_value_t enabled = toml_table_bool(table, "enabled");
      if (enabled.ok) server.enabled = enabled.u.b;
      toml_value_t format_on_save = toml_table_bool(table, "format_on_save");
      if (format_on_save.ok) server.format_on_save = format_on_save.u.b;
    }
  }

  toml_value_t vim_mode_val = toml_table_bool(toml, "vim_mode");
  if (vim_mode_val.ok) {
    into.vim_mode = vim_mode_val.u.b;
  }

  toml_value_t agent_enabled_val = toml_table_bool(toml, "agent_enabled");
  if (agent_enabled_val.ok) {
    into.agent_enabled = agent_enabled_val.u.b;
  }

  toml_table_t *llm_tab = toml_table_table(toml, "llm");
  if (llm_tab) {
    toml_value_t enabled = toml_table_bool(llm_tab, "enabled");
    if (enabled.ok) into.llm.enabled = enabled.u.b;

    if (std::optional<std::string> provider = TomlString(llm_tab, "provider")) into.llm.provider = *provider;

    if (std::optional<std::string> endpoint = TomlString(llm_tab, "endpoint")) into.llm.endpoint = *endpoint;

    if (std::optional<std::string> model = TomlString(llm_tab, "model")) into.llm.model = *model;

    if (std::optional<std::string> api_key = TomlString(llm_tab, "api_key")) into.llm.api_key = *api_key;

    toml_value_t debounce = toml_table_int(llm_tab, "debounce_ms");
    if (debounce.ok) into.llm.debounce_ms = (int)debounce.u.i;

    toml_value_t max_tok = toml_table_int(llm_tab, "max_tokens");
    if (max_tok.ok) into.llm.max_tokens = (int)max_tok.u.i;

    if (std::optional<double> temp = _TomlNumber(llm_tab, "temperature")) into.llm.temperature = (float)*temp;
  }

  toml_table_t *editor_tab = toml_table_table(toml, "editor");
  if (editor_tab) {
    toml_value_t ww = toml_table_bool(editor_tab, "word_wrap");
    if (ww.ok) into.editor.word_wrap = ww.u.b;

    toml_value_t acp = toml_table_bool(editor_tab, "auto_close_pairs");
    if (acp.ok) into.editor.auto_close_pairs = acp.u.b;

    toml_value_t sw = toml_table_bool(editor_tab, "show_whitespace");
    if (sw.ok) into.editor.show_whitespace = sw.u.b;

    toml_value_t ig = toml_table_bool(editor_tab, "indent_guides");
    if (ig.ok) into.editor.indent_guides = ig.u.b;

    toml_value_t sc = toml_table_bool(editor_tab, "spellcheck");
    if (sc.ok) into.editor.spellcheck = sc.u.b;

    toml_value_t ln = toml_table_bool(editor_tab, "line_numbers");
    if (ln.ok) into.editor.line_numbers = ln.u.b;

    toml_value_t mm = toml_table_bool(editor_tab, "minimap");
    if (mm.ok) into.editor.minimap = mm.u.b;

    toml_value_t ss = toml_table_bool(editor_tab, "sticky_scroll");
    if (ss.ok) into.editor.sticky_scroll = ss.u.b;

    toml_value_t bc = toml_table_bool(editor_tab, "breadcrumbs");
    if (bc.ok) into.editor.breadcrumbs = bc.u.b;

    toml_value_t fl = toml_table_bool(editor_tab, "font_ligatures");
    if (fl.ok) into.editor.font_ligatures = fl.u.b;

    toml_value_t ts = toml_table_int(editor_tab, "tab_size");
    if (ts.ok) into.editor.tab_size = (int)ts.u.i;

    toml_value_t fos = toml_table_bool(editor_tab, "format_on_save");
    if (fos.ok) into.editor.format_on_save = fos.u.b;

    toml_value_t ttw = toml_table_bool(editor_tab, "trim_trailing_whitespace");
    if (ttw.ok) into.editor.trim_trailing_whitespace = ttw.u.b;

    toml_value_t ifn = toml_table_bool(editor_tab, "insert_final_newline");
    if (ifn.ok) into.editor.insert_final_newline = ifn.u.b;

    if (std::optional<std::string> as = TomlString(editor_tab, "autosave")) into.editor.autosave = *as;

    toml_value_t asd = toml_table_int(editor_tab, "autosave_delay_ms");
    if (asd.ok) into.editor.autosave_delay_ms = (int)asd.u.i;

    toml_value_t lft = toml_table_int(editor_tab, "large_file_threshold");
    if (lft.ok && lft.u.i >= 0) into.editor.large_file_threshold = (U64)lft.u.i;

    if (std::optional<Error> error = _LoadStrings(editor_tab, "file_exclude", into.editor.file_exclude,
                                                  "editor.file_exclude")) {
      return error;
    }
  }

  toml_table_t *pr_tab = toml_table_table(toml, "pr");
  if (pr_tab) {
    if (std::optional<std::string> gh = TomlString(pr_tab, "gh_path")) into.pr.gh_path = *gh;
    if (std::optional<std::string> method = TomlString(pr_tab, "merge_method")) into.pr.merge_method = *method;

    toml_value_t pt = toml_table_int(pr_tab, "poll_timeout_s");
    if (pt.ok) into.pr.poll_timeout_s = (int)pt.u.i;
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

  return result;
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

auto Config::Save(std::string_view path) const -> bool
{
  return Save(path, Config{});
}

auto Config::Save(std::string_view path, const Config &defaults) const -> bool
{
  auto flag = [](bool b) { return std::string(b ? "true" : "false"); };
  auto string_array = [](const std::vector<std::string> &items) {
    std::string out = "[";
    for (size_t i = 0; i < items.size(); i++) out += (i ? ", " : "") + _TomlString(items[i]);
    return out + "]";
  };
  auto hex = [](Rgba c) {
    char buf[16];
    if ((c & 0xFF) == 0xFF) snprintf(buf, sizeof(buf), "#%06X", c >> 8);
    else snprintf(buf, sizeof(buf), "#%08X", c);
    return std::string(buf);
  };
  // `name = value` when the value isn't the default's.
  auto line = [](std::string &out, const char *name, const auto &value, const auto &base, std::string text) {
    if (value != base) out += std::string(name) + " = " + text + "\n";
  };
  // A [table] with its lines, left out when it has none.
  auto table = [](std::string &out, const std::string &name, const std::string &lines) {
    if (!lines.empty()) out += "\n[" + name + "]\n" + lines;
  };

  std::string toml =
    "# Your Redactor settings: the ones changed from the defaults (the\n"
    "# redactor.toml Redactor comes with). Changing a setting in the app\n"
    "# rewrites this file.\n";

  std::string top;
  line(top, "theme", theme, defaults.theme, _TomlString(theme));
  line(top, "keymap_preset", keymap_preset, defaults.keymap_preset, _TomlString(keymap_preset));
  line(top, "ui_scale", ui_scale, defaults.ui_scale, _TomlFloat(ui_scale));
  line(top, "terminal_cmd", terminal_cmd, defaults.terminal_cmd, string_array(terminal_cmd));
  line(top, "terminal_copy_on_select", terminal_copy_on_select, defaults.terminal_copy_on_select, _TomlString(terminal_copy_on_select));
  line(top, "terminal_font", terminal_font, defaults.terminal_font, _TomlString(terminal_font));
  line(top, "terminal_font_size", terminal_font_size, defaults.terminal_font_size, _TomlFloat(terminal_font_size));
  line(top, "terminal_line_height", terminal_line_height, defaults.terminal_line_height, _TomlFloat(terminal_line_height));
  line(top, "terminal_padding", terminal_padding, defaults.terminal_padding, _TomlFloat(terminal_padding));
  line(top, "terminal_letter_spacing", terminal_letter_spacing, defaults.terminal_letter_spacing, _TomlFloat(terminal_letter_spacing));
  line(top, "terminal_bold_is_bright", terminal_bold_is_bright, defaults.terminal_bold_is_bright, flag(terminal_bold_is_bright));
  line(top, "terminal_scrollback", terminal_scrollback, defaults.terminal_scrollback, std::to_string(terminal_scrollback));
  line(top, "terminal_cursor_style", terminal_cursor_style, defaults.terminal_cursor_style, _TomlString(terminal_cursor_style));
  line(top, "terminal_cursor_blink", terminal_cursor_blink, defaults.terminal_cursor_blink, flag(terminal_cursor_blink));
  line(top, "terminal_theme", terminal_theme, defaults.terminal_theme, _TomlString(terminal_theme));
  line(top, "terminal_option_as_alt", terminal_option_as_alt, defaults.terminal_option_as_alt, _TomlString(terminal_option_as_alt));
  line(top, "terminal_word_delimiters", terminal_word_delimiters, defaults.terminal_word_delimiters, _TomlString(terminal_word_delimiters));
  line(top, "agent_enabled", agent_enabled, defaults.agent_enabled, flag(agent_enabled));
  line(top, "agent_cmd", agent_cmd, defaults.agent_cmd, string_array(agent_cmd));
  line(top, "claude_acp_package", claude_acp_package, defaults.claude_acp_package, _TomlString(claude_acp_package));
  line(top, "agent_templates", agent_templates, defaults.agent_templates, string_array(agent_templates));
  line(top, "font_ui", font_ui, defaults.font_ui, _TomlString(font_ui));
  line(top, "font_code", font_code, defaults.font_code, _TomlString(font_code));
  line(top, "font_ui_bold", font_ui_bold, defaults.font_ui_bold, _TomlString(font_ui_bold));
  line(top, "font_ui_italic", font_ui_italic, defaults.font_ui_italic, _TomlString(font_ui_italic));
  line(top, "font_fallback", font_fallback, defaults.font_fallback, string_array(font_fallback));
  line(top, "vim_mode", vim_mode, defaults.vim_mode, flag(vim_mode));
  line(top, "sidebar_side", sidebar_side, defaults.sidebar_side, _TomlString(sidebar_side));
  line(top, "sidebar_hidden", sidebar_hidden, defaults.sidebar_hidden, string_array(sidebar_hidden));
  line(top, "sidebar_order", sidebar_order, defaults.sidebar_order, string_array(sidebar_order));
  if (!top.empty()) toml += "\n" + top;

  std::string debug;
  line(debug, "enabled_contexts", enabled_contexts, defaults.enabled_contexts, string_array(enabled_contexts));
  table(toml, "debug", debug);

  std::string ed;
  const EditorConfig &base_ed = defaults.editor;
  line(ed, "word_wrap", editor.word_wrap, base_ed.word_wrap, flag(editor.word_wrap));
  line(ed, "auto_close_pairs", editor.auto_close_pairs, base_ed.auto_close_pairs, flag(editor.auto_close_pairs));
  line(ed, "show_whitespace", editor.show_whitespace, base_ed.show_whitespace, flag(editor.show_whitespace));
  line(ed, "indent_guides", editor.indent_guides, base_ed.indent_guides, flag(editor.indent_guides));
  line(ed, "spellcheck", editor.spellcheck, base_ed.spellcheck, flag(editor.spellcheck));
  line(ed, "line_numbers", editor.line_numbers, base_ed.line_numbers, flag(editor.line_numbers));
  line(ed, "minimap", editor.minimap, base_ed.minimap, flag(editor.minimap));
  line(ed, "sticky_scroll", editor.sticky_scroll, base_ed.sticky_scroll, flag(editor.sticky_scroll));
  line(ed, "breadcrumbs", editor.breadcrumbs, base_ed.breadcrumbs, flag(editor.breadcrumbs));
  line(ed, "font_ligatures", editor.font_ligatures, base_ed.font_ligatures, flag(editor.font_ligatures));
  line(ed, "tab_size", editor.tab_size, base_ed.tab_size, std::to_string(editor.tab_size));
  line(ed, "format_on_save", editor.format_on_save, base_ed.format_on_save, flag(editor.format_on_save));
  line(ed, "trim_trailing_whitespace", editor.trim_trailing_whitespace, base_ed.trim_trailing_whitespace, flag(editor.trim_trailing_whitespace));
  line(ed, "insert_final_newline", editor.insert_final_newline, base_ed.insert_final_newline, flag(editor.insert_final_newline));
  line(ed, "autosave", editor.autosave, base_ed.autosave, _TomlString(editor.autosave));
  line(ed, "autosave_delay_ms", editor.autosave_delay_ms, base_ed.autosave_delay_ms, std::to_string(editor.autosave_delay_ms));
  line(ed, "large_file_threshold", editor.large_file_threshold, base_ed.large_file_threshold, std::to_string(editor.large_file_threshold));
  line(ed, "file_exclude", editor.file_exclude, base_ed.file_exclude, string_array(editor.file_exclude));
  table(toml, "editor", ed);

  std::string prs;
  const PrConfig &base_pr = defaults.pr;
  line(prs, "gh_path", pr.gh_path, base_pr.gh_path, _TomlString(pr.gh_path));
  line(prs, "merge_method", pr.merge_method, base_pr.merge_method, _TomlString(pr.merge_method));
  line(prs, "poll_timeout_s", pr.poll_timeout_s, base_pr.poll_timeout_s, std::to_string(pr.poll_timeout_s));
  table(toml, "pr", prs);

  // Sorted, so saving twice writes the same file.
  std::string keys;
  for (const auto &[cmd, shortcut] : std::map(keybindings.begin(), keybindings.end())) {
    auto base = defaults.keybindings.find(cmd);
    if (base == defaults.keybindings.end() || base->second != shortcut) {
      keys += _TomlString(cmd) + " = " + _TomlString(shortcut) + "\n";
    }
  }
  table(toml, "keybindings", keys);

  std::string ai;
  const LlmConfig &base_llm = defaults.llm;
  line(ai, "enabled", llm.enabled, base_llm.enabled, flag(llm.enabled));
  line(ai, "provider", llm.provider, base_llm.provider, _TomlString(llm.provider));
  line(ai, "endpoint", llm.endpoint, base_llm.endpoint, _TomlString(llm.endpoint));
  line(ai, "model", llm.model, base_llm.model, _TomlString(llm.model));
  line(ai, "api_key", llm.api_key, base_llm.api_key, _TomlString(llm.api_key));
  line(ai, "debounce_ms", llm.debounce_ms, base_llm.debounce_ms, std::to_string(llm.debounce_ms));
  line(ai, "max_tokens", llm.max_tokens, base_llm.max_tokens, std::to_string(llm.max_tokens));
  line(ai, "temperature", llm.temperature, base_llm.temperature, _TomlFloat(llm.temperature));
  table(toml, "llm", ai);

  // Only the colors changed from the theme's.
  std::string colors;
  for (const auto &[key, color] : std::map(color_overrides.begin(), color_overrides.end())) {
    auto base = defaults.color_overrides.find(key);
    if (base == defaults.color_overrides.end() || base->second != color) {
      colors += _TomlString(key) + " = \"" + hex(color) + "\"\n";
    }
  }
  table(toml, "colors", colors);

  for (const LspServerConfig &server : lsp) {
    auto base = std::find_if(defaults.lsp.begin(), defaults.lsp.end(),
                             [&](const LspServerConfig &s) { return s.name == server.name; });
    if (base != defaults.lsp.end() && *base == server) continue;
    toml += "\n[lsp." + _TomlString(server.name) + "]\n";
    bool base_enabled = base == defaults.lsp.end() || base->enabled;
    if (server.enabled != base_enabled) toml += "enabled = " + flag(server.enabled) + "\n";
    if (!server.command.empty()) toml += "command = " + string_array(server.command) + "\n";
    if (!server.extensions.empty()) toml += "extensions = " + string_array(server.extensions) + "\n";
    if (!server.root_markers.empty()) toml += "root_markers = " + string_array(server.root_markers) + "\n";
    if (!server.language_id.empty()) toml += "language_id = " + _TomlString(server.language_id) + "\n";
    if (server.format_on_save) toml += "format_on_save = " + flag(*server.format_on_save) + "\n";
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
  SetUiTheme(name == "light" ? UiTheme::LIGHT : UiTheme::DARK);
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

// "%g" of a float without float noise (1.1f prints as 1.1).
static auto _ShortNumber(double value) -> std::string
{
  char buf[32];
  snprintf(buf, sizeof buf, "%g", value);
  return buf;
}

auto Config::ClampToValid() -> std::vector<Error>
{
  std::vector<Error> problems;
  const Config defaults;
  // `value` moved into [lo, hi]; NaN (TOML has nan) becomes the default.
  auto range = [&](const char *name, auto &value, auto lo, auto hi, auto fallback) {
    using T = std::remove_reference_t<decltype(value)>;
    if (value >= (T)lo && value <= (T)hi) return;
    T was = value;
    if constexpr (std::is_floating_point_v<T>) {
      value = std::isnan(was) ? (T)fallback : was < (T)lo ? (T)lo : (T)hi;
    } else {
      value = was < (T)lo ? (T)lo : (T)hi;
    }
    problems.push_back(std::string(name) + " must be between " + _ShortNumber(lo) + " and " + _ShortNumber(hi) +
                       " (was " + _ShortNumber(was) + ", using " + _ShortNumber(value) + ")");
  };
  // `value` one of `choices`, else the default.
  auto choice = [&](const char *name, std::string &value, std::initializer_list<const char *> choices,
                    const std::string &fallback) {
    for (const char *c : choices) if (value == c) return;
    std::string list;
    size_t i = 0;
    for (const char *c : choices) {
      list += (i == 0 ? "\"" : i + 1 == choices.size() ? " or \"" : ", \"") + std::string(c) + "\"";
      i++;
    }
    problems.push_back(std::string(name) + " must be " + list + " (was \"" + value + "\", using \"" + fallback + "\")");
    value = fallback;
  };

  range("ui_scale", ui_scale, 0.25, 5.0, defaults.ui_scale);
  range("terminal_font_size", terminal_font_size, TERMINAL_FONT_SIZE_MIN, TERMINAL_FONT_SIZE_MAX, defaults.terminal_font_size);
  range("terminal_line_height", terminal_line_height, TERMINAL_LINE_HEIGHT_MIN, TERMINAL_LINE_HEIGHT_MAX, defaults.terminal_line_height);
  range("terminal_padding", terminal_padding, 0.0, TERMINAL_PADDING_MAX, defaults.terminal_padding);
  range("terminal_letter_spacing", terminal_letter_spacing, TERMINAL_LETTER_SPACING_MIN, TERMINAL_LETTER_SPACING_MAX,
        defaults.terminal_letter_spacing);
  range("terminal_scrollback", terminal_scrollback, 0, TERMINAL_SCROLLBACK_MAX, defaults.terminal_scrollback);
  choice("terminal_cursor_style", terminal_cursor_style, {"block", "bar", "underline"}, defaults.terminal_cursor_style);
  choice("terminal_option_as_alt", terminal_option_as_alt, {"none", "left", "right", "both"}, defaults.terminal_option_as_alt);
  {
    bool known = terminal_theme.empty();
    for (const TerminalTheme &preset : TerminalThemes()) known = known || terminal_theme == preset.id;
    if (!known) {
      problems.push_back("terminal_theme must be empty or the name of a preset (was \"" + terminal_theme + "\", using the theme's colours)");
      terminal_theme = defaults.terminal_theme;
    }
  }
  choice("editor.autosave", editor.autosave, {"off", "after_delay", "on_focus_change"}, defaults.editor.autosave);
  range("editor.autosave_delay_ms", editor.autosave_delay_ms, 100, 600000, defaults.editor.autosave_delay_ms);
  range("editor.tab_size", editor.tab_size, 1, 8, defaults.editor.tab_size);
  choice("pr.merge_method", pr.merge_method, {"squash", "merge", "rebase"}, defaults.pr.merge_method);
  choice("terminal_copy_on_select", terminal_copy_on_select, {"off", "clipboard", "primary"},
         defaults.terminal_copy_on_select);
  if (pr.gh_path.empty()) {
    problems.push_back("pr.gh_path must not be empty (using \"" + defaults.pr.gh_path + "\")");
    pr.gh_path = defaults.pr.gh_path;
  }
  range("pr.poll_timeout_s", pr.poll_timeout_s, 10, 3600, defaults.pr.poll_timeout_s);
  range("llm.temperature", llm.temperature, 0.0, 2.0, defaults.llm.temperature);
  range("llm.max_tokens", llm.max_tokens, 1, 8192, defaults.llm.max_tokens);
  return problems;
}
