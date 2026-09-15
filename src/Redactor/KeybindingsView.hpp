#pragma once
#include "UI/Builder.hpp"
#include "UI/TextInput.hpp"
#include <string>

struct RedactorWindow;

struct KeybindingsView {
  std::string editing_command_id;
  bool waiting_for_key = false;
  TextInput filter_input;

  void Draw(RedactorWindow &window, UiBuilder &ui);
};
