#pragma once
#include "Gfx/UiBuilder.hpp"
#include <string>

struct RedactorWindow;
struct Ext;

struct ExtensionView {
  std::string last_name;
  std::string readme_content;
  void Draw(RedactorWindow &window, UiBuilder &ui, Ext *ext);
};
