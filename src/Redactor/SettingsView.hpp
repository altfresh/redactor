#pragma once
#include "UI/Builder.hpp"
#include "UI/TextInput.hpp"
#include <string>
#include <unordered_map>

struct RedactorWindow;

struct SettingsView {
  std::string editing_command_id;
  bool waiting_for_key = false;

  // The list of installed fonts open under the UI Font, Code Font or
  // Terminal Font row.
  enum class FontPicker { NONE, UI, CODE, TERMINAL };
  FontPicker font_picker = FontPicker::NONE;
  TextInput font_filter;

  void Draw(RedactorWindow &window, UiBuilder &ui);
  void CloseFontPicker();

private:
  // Font files' family names, read once each.
  std::unordered_map<std::string, std::string> font_names;

  auto FontName(const std::string &path) -> const std::string &;
  void PutFontRow(RedactorWindow &window, UiBuilder &ui, FontPicker which, const char *label);
  void PutFontList(RedactorWindow &window, UiBuilder &ui, FontPicker which);
};
