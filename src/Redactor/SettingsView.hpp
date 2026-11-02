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

  // The shell command and the word delimiters, edited in place: Enter
  // saves, Escape puts back what's saved.
  TextInput shell_input;
  TextInput delimiters_input;
  // The terminal colour list open under its row.
  bool terminal_theme_open = false;

  // `terminal_only`: Appearance and Terminal alone, for a --terminal window.
  void Draw(RedactorWindow &window, UiBuilder &ui, bool terminal_only = false);
  void CloseFontPicker();
  // The text field with the keyboard (the font filter, the shell command,
  // the word delimiters), if one has it.
  auto FocusedInput() -> TextInput *;
  // A key or text for the focused text field; true when it took it.
  bool HandleEvent(RedactorWindow &window, SDL_Event &event);
  // A shell command as one line ("zsh -l"), and back: blanks split words,
  // quotes ('' or "") keep them in one.
  static auto JoinCommand(const std::vector<std::string> &words) -> std::string;
  static auto SplitCommand(std::string_view line) -> std::vector<std::string>;

private:
  // Font files' family names, read once each.
  std::unordered_map<std::string, std::string> font_names;

  auto FontName(const std::string &path) -> const std::string &;
  void PutTerminalSettings(RedactorWindow &window, UiBuilder &ui);
  // Saves what the text field says to its setting.
  void CommitInput(RedactorWindow &window, TextInput &input);
  void PutFontRow(RedactorWindow &window, UiBuilder &ui, FontPicker which, const char *label);
  void PutFontList(RedactorWindow &window, UiBuilder &ui, FontPicker which);
};
