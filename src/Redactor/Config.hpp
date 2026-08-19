#pragma once

#include "Ext/HighlightScopes.hpp"
#include "Terminal/TermColor.hpp"
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>

struct Config
{
  using Error = std::string;

  F32 ui_scale=1;

  std::string theme = "dark";
  std::vector<std::string> terminal_cmd;
  std::vector<std::string> enabled_contexts;
  std::string font_ui;
  std::string font_code;

  std::unordered_map<std::string, Rgba> colorscheme;

  static
  auto Load(std::string_view path) -> std::variant<Config, Error>;

  static
  auto ParseHex(std::string_view hex) -> std::optional<Rgba>;

  auto GetTermColorscheme() -> std::variant<TermColorscheme, Error>;
  auto GetHighlightScopes() -> HighlightScopes;
  auto Save(std::string_view path) const -> bool;
  void SetTheme(std::string_view name);
};

