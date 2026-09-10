#pragma once
#include "UI/Builder.hpp"
#include <string>

struct RedactorWindow;

struct SettingsView {
  std::string editing_command_id;
  bool waiting_for_key = false;
  void Draw(RedactorWindow &window, UiBuilder &ui);
};
