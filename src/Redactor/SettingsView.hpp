#pragma once
#include "UI/Builder.hpp"
#include <string>

struct Redactor;
struct RedactorWindow;

struct SettingsView {
  std::string editing_command_id;
  bool waiting_for_key = false;
  void Draw(Redactor &redactor, UiBuilder &ui);
  void Draw(RedactorWindow &window, UiBuilder &ui);
};
