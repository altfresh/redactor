#include "Config.hpp"
#include "Doctor/Doctor.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Basics/FS.hpp"
#include "Terminal/TermColor.hpp"
#include "toml.h"
#include "Basics/Defer.hpp"
#include "UI/Theme.hpp"
#include <cstdlib>
#include <optional>
#include <cstring>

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
  {"terminal.magenta",    0xEEEE33FF},
  {"terminal.white",      0xEEEEEEFF},
  {"terminal.light_black",   0x777777FF},
  {"terminal.light_red",     0xFF7777FF},
  {"terminal.light_green",   0x77FF77FF},
  {"terminal.light_yellow",  0xFFFF77FF},
  {"terminal.light_blue",    0x7777FFFF},
  {"terminal.light_cyan",    0x77FFFFFF},
  {"terminal.light_magenta", 0xFFFF77FF},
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

auto Config::Load(std::string_view path) -> std::variant<Config, Error>
{
  Doctor::LogInfo("Loading config from: %.*s\n", (int)path.size(), path.data());

  Config result;

  auto file = FS::ReadRawFileString(path);
  if (!file.has_value()) {
    return "couldn't open "+std::string(path);
  }

  char errbuf[1024];
  std::string file_copy = *file;
  toml_table_t *toml = toml_parse(file_copy.data(), errbuf, sizeof errbuf);

  if (toml == nullptr) {
    return "toml error "+std::string(errbuf);
  }
  
  auto toml_guard = Defer([toml]{toml_free(toml);});
  
  toml_array_t *terminal_cmd = toml_table_array(toml, "terminal_cmd");
  if (terminal_cmd) {
    I64 terminal_cmd_len = toml_array_len(terminal_cmd);
    for (I64 i=0; i<terminal_cmd_len; i++) {
      toml_value_t arg = toml_array_string(terminal_cmd, i);
      if (!arg.ok) {
        return "expected string in terminal_cmd";
      }

      result.terminal_cmd.push_back(arg.u.s);
      free(arg.u.s);
    }
  }

  toml_array_t *agent_cmd = toml_table_array(toml, "agent_cmd");
  if (agent_cmd) {
    result.agent_cmd.clear();
    I64 agent_cmd_len = toml_array_len(agent_cmd);
    for (I64 i=0; i<agent_cmd_len; i++) {
      toml_value_t arg = toml_array_string(agent_cmd, i);
      if (!arg.ok) {
        return "expected string in agent_cmd";
      }

      result.agent_cmd.push_back(arg.u.s);
      free(arg.u.s);
    }
  }

  toml_table_t *debug_table = toml_table_table(toml, "debug");
  if (debug_table != nullptr) {
    toml_array_t *enabled_contexts = toml_table_array(debug_table, "enabled_contexts");
    if (enabled_contexts) {
      I64 enabled_contexts_len = toml_array_len(enabled_contexts);
      for (I64 i=0; i<enabled_contexts_len; i++) {
        toml_value_t context = toml_array_string(enabled_contexts, i);
        if (!context.ok) {
          return "expected string in debug.enabled_contexts";
        }

        result.enabled_contexts.push_back(context.u.s);
        free(context.u.s);
      }
    }
  }

  toml_value_t theme_val = toml_table_string(toml, "theme");
  if (theme_val.ok) {
    result.theme = theme_val.u.s;
    free(theme_val.u.s);
  }

  toml_value_t ui_scale = toml_table_double(toml, "ui_scale");
  if (!ui_scale.ok) {
    result.ui_scale = 1.0;
  } else {
    result.ui_scale = ui_scale.u.d;
  }

  toml_value_t font_ui = toml_table_string(toml, "font_ui");
  if (!font_ui.ok) {
    return "invalid value for font_ui";
  }
  result.font_ui = font_ui.u.s;
  free(font_ui.u.s);

  toml_value_t font_code = toml_table_string(toml, "font_code");
  if (!font_code.ok) {
    return "invalid value for font_code";
  }
  result.font_code = font_code.u.s;
  free(font_code.u.s);

  for (auto [key, out] : {std::pair{"font_ui_bold", &result.font_ui_bold}, std::pair{"font_ui_italic", &result.font_ui_italic}}) {
    toml_value_t face = toml_table_string(toml, key);
    if (face.ok) {
      *out = face.u.s;
      free(face.u.s);
    }
  }

  if (toml_array_t *font_fallback = toml_table_array(toml, "font_fallback")) {
    I64 len = toml_array_len(font_fallback);
    for (I64 i = 0; i < len; i++) {
      toml_value_t font_path = toml_array_string(font_fallback, i);
      if (!font_path.ok) {
        return "expected string in font_fallback";
      }
      result.font_fallback.push_back(font_path.u.s);
      free(font_path.u.s);
    }
  }

  if (toml_table_t *lsp = toml_table_table(toml, "lsp")) {
    for (int i = 0; i < toml_table_len(lsp); i++) {
      int key_len = 0;
      const char *key = toml_table_key(lsp, i, &key_len);
      toml_table_t *table = key ? toml_table_table(lsp, key) : nullptr;
      if (!table) {
        return "expected a table in [lsp]";
      }
      LspServerConfig server;
      server.name.assign(key, key_len);
      for (auto [field, out] : {std::pair{"command", &server.command}, std::pair{"extensions", &server.extensions},
                                std::pair{"root_markers", &server.root_markers}}) {
        toml_array_t *array = toml_table_array(table, field);
        if (!array) continue;
        for (int j = 0; j < toml_array_len(array); j++) {
          toml_value_t item = toml_array_string(array, j);
          if (!item.ok) {
            return "expected strings in lsp." + server.name + "." + field;
          }
          out->push_back(item.u.s);
          free(item.u.s);
        }
      }
      toml_value_t language_id = toml_table_string(table, "language_id");
      if (language_id.ok) {
        server.language_id = language_id.u.s;
        free(language_id.u.s);
      }
      toml_value_t enabled = toml_table_bool(table, "enabled");
      if (enabled.ok) server.enabled = enabled.u.b;
      toml_value_t format_on_save = toml_table_bool(table, "format_on_save");
      if (format_on_save.ok) server.format_on_save = format_on_save.u.b;
      result.lsp.push_back(std::move(server));
    }
  }

  toml_value_t vim_mode_val = toml_table_bool(toml, "vim_mode");
  if (vim_mode_val.ok) {
    result.vim_mode = vim_mode_val.u.b;
  }

  toml_table_t *llm_tab = toml_table_table(toml, "llm");
  if (llm_tab) {
    toml_value_t enabled = toml_table_bool(llm_tab, "enabled");
    if (enabled.ok) result.llm.enabled = enabled.u.b;

    toml_value_t provider = toml_table_string(llm_tab, "provider");
    if (provider.ok) { result.llm.provider = provider.u.s; free(provider.u.s); }

    toml_value_t endpoint = toml_table_string(llm_tab, "endpoint");
    if (endpoint.ok) { result.llm.endpoint = endpoint.u.s; free(endpoint.u.s); }

    toml_value_t model = toml_table_string(llm_tab, "model");
    if (model.ok) { result.llm.model = model.u.s; free(model.u.s); }

    toml_value_t api_key = toml_table_string(llm_tab, "api_key");
    if (api_key.ok) { result.llm.api_key = api_key.u.s; free(api_key.u.s); }

    toml_value_t debounce = toml_table_int(llm_tab, "debounce_ms");
    if (debounce.ok) result.llm.debounce_ms = (int)debounce.u.i;

    toml_value_t max_tok = toml_table_int(llm_tab, "max_tokens");
    if (max_tok.ok) result.llm.max_tokens = (int)max_tok.u.i;

    toml_value_t temp = toml_table_double(llm_tab, "temperature");
    if (temp.ok) result.llm.temperature = (float)temp.u.d;
  }

  toml_table_t *editor_tab = toml_table_table(toml, "editor");
  if (editor_tab) {
    toml_value_t ww = toml_table_bool(editor_tab, "word_wrap");
    if (ww.ok) result.editor.word_wrap = ww.u.b;

    toml_value_t acp = toml_table_bool(editor_tab, "auto_close_pairs");
    if (acp.ok) result.editor.auto_close_pairs = acp.u.b;

    toml_value_t ln = toml_table_bool(editor_tab, "line_numbers");
    if (ln.ok) result.editor.line_numbers = ln.u.b;

    toml_value_t mm = toml_table_bool(editor_tab, "minimap");
    if (mm.ok) result.editor.minimap = mm.u.b;

    toml_value_t fl = toml_table_bool(editor_tab, "font_ligatures");
    if (fl.ok) result.editor.font_ligatures = fl.u.b;

    toml_value_t ts = toml_table_int(editor_tab, "tab_size");
    if (ts.ok) result.editor.tab_size = (int)ts.u.i;

    toml_value_t fos = toml_table_bool(editor_tab, "format_on_save");
    if (fos.ok) result.editor.format_on_save = fos.u.b;
  }

  toml_table_t *kb_tab = toml_table_table(toml, "keybindings");
  if (kb_tab) {
    for (I64 i = 0; i < kb_tab->nkval; i++) {
      int keylen;
      const char *key = toml_table_key(kb_tab, i, &keylen);
      toml_value_t val = toml_table_string(kb_tab, key);
      if (val.ok) {
        result.keybindings[key] = val.u.s;
        free(val.u.s);
      }
    }
  }

  toml_table_t *colors_table = toml_table_table(toml, "colors");
  for (I64 i=0; colors_table && i<colors_table->nkval; i++) {
    int keylen;
    const char *key = toml_table_key(colors_table, i, &keylen);

    toml_value_t string = toml_table_string(colors_table, key);
    if (!string.ok) {
      return "invalid color entry "+std::string(key);
    }
    auto string_guard = Defer([&]{free(string.u.s);});

    std::optional<Rgba> color = ParseHex(string.u.s);
    if (!color.has_value()) {
      return "invalid color value: "+std::string(key)+"="+std::string(string.u.s);
    }

    if (!_IsThemeColor(key, *color)) {
      result.color_overrides[key] = *color;
    }
  }
  result.SetTheme(result.theme);

  return result;
}

auto Config::GetTermColorscheme() -> std::variant<TermColorscheme, Error>
{
  std::vector<std::string> missing;
  auto add = [&](std::string k)->Rgba{
    if (this->colorscheme.contains(k)) {
      return this->colorscheme.at(k);
    }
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
  result.dark[5] = add("terminal.cyan");
  result.dark[6] = add("terminal.magenta");
  result.dark[7] = add("terminal.white");

  result.light[0] = add("terminal.light_black");
  result.light[1] = add("terminal.light_red");
  result.light[2] = add("terminal.light_green");
  result.light[3] = add("terminal.light_yellow");
  result.light[4] = add("terminal.light_blue");
  result.light[5] = add("terminal.light_cyan");
  result.light[6] = add("terminal.light_magenta");
  result.light[7] = add("terminal.light_white");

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

// A TOML basic string: quoted, with quotes and backslashes (Windows paths) escaped.
static auto _TomlString(std::string_view text) -> std::string
{
  std::string out = "\"";
  for (char c : text) {
    if (c == '"' || c == '\\') out += '\\';
    out += c;
  }
  return out + "\"";
}

auto Config::Save(std::string_view path) const -> bool
{
  std::string toml;
  toml += "theme = \"" + theme + "\"\n";
  toml += "ui_scale = " + std::to_string(ui_scale) + "\n";
  if (!terminal_cmd.empty()) {
    toml += "terminal_cmd = [";
    for (size_t i = 0; i < terminal_cmd.size(); i++) {
      toml += "\"" + terminal_cmd[i] + "\"";
      if (i < terminal_cmd.size() - 1) toml += ", ";
    }
    toml += "]\n";
  }
  if (!agent_cmd.empty()) {
    toml += "agent_cmd = [";
    for (size_t i = 0; i < agent_cmd.size(); i++) {
      toml += "\"" + agent_cmd[i] + "\"";
      if (i < agent_cmd.size() - 1) toml += ", ";
    }
    toml += "]\n";
  }
  toml += "font_ui = \"" + font_ui + "\"\n";
  toml += "font_code = \"" + font_code + "\"\n";
  if (!font_ui_bold.empty()) toml += "font_ui_bold = " + _TomlString(font_ui_bold) + "\n";
  if (!font_ui_italic.empty()) toml += "font_ui_italic = " + _TomlString(font_ui_italic) + "\n";
  if (!font_fallback.empty()) {
    toml += "font_fallback = [";
    for (size_t i = 0; i < font_fallback.size(); i++) {
      toml += (i ? ", " : "") + _TomlString(font_fallback[i]);
    }
    toml += "]\n";
  }
  toml += "vim_mode = " + std::string(vim_mode ? "true" : "false") + "\n\n";

  if (!enabled_contexts.empty()) {
    toml += "[debug]\n";
    toml += "enabled_contexts = [\n";
    for (size_t i = 0; i < enabled_contexts.size(); i++) {
      toml += "  \"" + enabled_contexts[i] + "\"";
      if (i < enabled_contexts.size() - 1) toml += ",";
      toml += "\n";
    }
    toml += "]\n\n";
  }

  toml += "[editor]\n";
  toml += "word_wrap = " + std::string(editor.word_wrap ? "true" : "false") + "\n";
  toml += "auto_close_pairs = " + std::string(editor.auto_close_pairs ? "true" : "false") + "\n";
  toml += "line_numbers = " + std::string(editor.line_numbers ? "true" : "false") + "\n";
  toml += "minimap = " + std::string(editor.minimap ? "true" : "false") + "\n";
  toml += "font_ligatures = " + std::string(editor.font_ligatures ? "true" : "false") + "\n";
  toml += "tab_size = " + std::to_string(editor.tab_size) + "\n";
  toml += "format_on_save = " + std::string(editor.format_on_save ? "true" : "false") + "\n\n";

  if (!keybindings.empty()) {
    toml += "[keybindings]\n";
    for (const auto &[cmd, shortcut] : keybindings) {
      toml += "\"" + cmd + "\" = \"" + shortcut + "\"\n";
    }
    toml += "\n";
  }

  toml += "[llm]\n";
  toml += "enabled = " + std::string(llm.enabled ? "true" : "false") + "\n";
  toml += "provider = \"" + llm.provider + "\"\n";
  toml += "endpoint = \"" + llm.endpoint + "\"\n";
  toml += "model = \"" + llm.model + "\"\n";
  if (!llm.api_key.empty()) {
    toml += "api_key = \"" + llm.api_key + "\"\n";
  }
  toml += "debounce_ms = " + std::to_string(llm.debounce_ms) + "\n";
  toml += "max_tokens = " + std::to_string(llm.max_tokens) + "\n";
  toml += "temperature = " + std::to_string(llm.temperature) + "\n\n";

  // Only the colors changed from the theme's.
  toml += "[colors]\n";
  auto hex = [](Rgba c) {
    char buf[16];
    if ((c & 0xFF) == 0xFF) snprintf(buf, sizeof(buf), "#%06X", c >> 8);
    else snprintf(buf, sizeof(buf), "#%08X", c);
    return std::string(buf);
  };

  for (auto &[k, v] : color_overrides) {
    toml += "\"" + k + "\" = \"" + hex(v) + "\"\n";
  }

  auto string_array = [](const std::vector<std::string> &items) {
    std::string out = "[";
    for (size_t i = 0; i < items.size(); i++) out += (i ? ", " : "") + _TomlString(items[i]);
    return out + "]";
  };
  for (const LspServerConfig &server : lsp) {
    toml += "\n[lsp." + _TomlString(server.name) + "]\n";
    if (!server.enabled) toml += "enabled = false\n";
    if (!server.command.empty()) toml += "command = " + string_array(server.command) + "\n";
    if (!server.extensions.empty()) toml += "extensions = " + string_array(server.extensions) + "\n";
    if (!server.root_markers.empty()) toml += "root_markers = " + string_array(server.root_markers) + "\n";
    if (!server.language_id.empty()) toml += "language_id = " + _TomlString(server.language_id) + "\n";
    if (server.format_on_save) toml += "format_on_save = " + std::string(*server.format_on_save ? "true" : "false") + "\n";
  }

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
// keymap). Plain character keys can't start a shortcut (they're for typing),
// so vim's are its Ctrl+W window commands.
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
  } else if (preset == "sublime") {
    keybindings["workbench.action.toggleSidebar"] = "Ctrl+K Ctrl+B";
    keybindings["workbench.action.splitEditorRight"] = "Alt+Shift+2";
    keybindings["workbench.action.splitEditorDown"] = "Alt+Shift+8";
    keybindings["workbench.action.gotoSymbol"] = "Ctrl+R";
    keybindings["workbench.action.showAllSymbols"] = "Ctrl+Shift+R";
  }
  // "standard": the defaults
}

bool Config::Validate(std::string &out_error) const
{
  out_error.clear();
  if (ui_scale < 0.25f || ui_scale > 5.0f) {
    out_error = "ui_scale must be between 0.25 and 5.0";
    return false;
  }
  if (editor.tab_size < 1 || editor.tab_size > 8) {
    out_error = "editor.tab_size must be between 1 and 8";
    return false;
  }
  if (llm.temperature < 0.0f || llm.temperature > 2.0f) {
    out_error = "llm.temperature must be between 0.0 and 2.0";
    return false;
  }
  if (llm.max_tokens < 1 || llm.max_tokens > 8192) {
    out_error = "llm.max_tokens must be between 1 and 8192";
    return false;
  }
  return true;
}

