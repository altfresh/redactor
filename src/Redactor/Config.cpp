#include "Config.hpp"
#include "Doctor/Doctor.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Basics/FS.hpp"
#include "Terminal/TermColor.hpp"
#include "toml.h"
#include "Basics/Defer.hpp"
#include <cstdlib>
#include <optional>
#include <cstring>

auto Config::ParseHex(std::string_view hex) -> std::optional<Rgba>
{
  if (hex.length() != 7 || hex[0] != '#') {
    return std::nullopt;
  }

  char buf[7];
  memcpy(buf, hex.data() + 1, 6);
  buf[6] = '\0';

  char *end;
  long n = strtoul(buf, &end, 16);
  if (end != buf + 6) {
    return std::nullopt;
  }

  return (n<<8)|0xFF;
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
  toml_table_t *toml = toml_parse((char*)file->c_str(), errbuf, sizeof errbuf);

  if (toml == nullptr) {
    return "toml error "+std::string(errbuf);
  }
  
  auto toml_guard = Defer([toml]{toml_free(toml);});
  
  toml_array_t *terminal_cmd = toml_table_array(toml, "terminal_cmd");
  if (terminal_cmd) {
    size_t terminal_cmd_len = toml_array_len(terminal_cmd);
    for (I64 i=0; i<terminal_cmd_len; i++) {
      toml_value_t arg = toml_array_string(terminal_cmd, i);
      if (!arg.ok) {
        return "expected string in terminal_cmd";
      }

      result.terminal_cmd.push_back(arg.u.s);
    }
  }

  toml_table_t *debug_table = toml_table_table(toml, "debug");
  if (debug_table != nullptr) {
    toml_array_t *enabled_contexts = toml_table_array(debug_table, "enabled_contexts");
    if (enabled_contexts) {
      size_t enabled_contexts_len = toml_array_len(enabled_contexts);
      for (I64 i=0; i<enabled_contexts_len; i++) {
        toml_value_t context = toml_array_string(enabled_contexts, i);
        if (!context.ok) {
          return "expected string in debug.enabled_contexts";
        }

        result.enabled_contexts.push_back(context.u.s);
      }
    }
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

  toml_value_t font_code = toml_table_string(toml, "font_code");
  if (!font_code.ok) {
    return "invalid value for font_code";
  }
  result.font_code = font_code.u.s;

  toml_table_t *colors_table = toml_table_table(toml, "colors");
  if (colors_table == nullptr) {
    return "expected a [colors] table";
  }

  auto colors_table_len = toml_table_len(colors_table);
  for (I64 i=0; i<colors_table->nkval; i++) {
    int keylen;
    const char *key = toml_table_key(colors_table, i, &keylen);

    toml_value_t string = toml_table_string(colors_table, key);
    if (!string.ok) {
      return "invalid color entry "+std::string(key);
    }

    std::optional<Rgba> color = ParseHex(string.u.s);
    if (!color.has_value()) {
      return "invalid color value: "+std::string(key)+"="+std::string(string.u.s); 
    }

    result.colorscheme[key] = *color;
  }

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
