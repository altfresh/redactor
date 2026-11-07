#pragma once

#include <functional>
#include <string>
#include <string_view>

struct RedactorWindow;
struct Editor;

struct CommandContext {
  RedactorWindow *window = nullptr;

  // Headless/test contexts construct with no window rather than binding a
  // reference to a dereferenced null pointer, which is undefined behavior
  // even when the reference is never actually read through.
  CommandContext() = default;
  CommandContext(RedactorWindow &w) : window(&w) {}

  // The focused editor, or null when none is open. Defined in
  // RedactorWindow.cpp, next to RedactorWindow::GetEditor.
  ::Editor *Editor() const;
};

struct Command {
  std::string id;
  std::string title;
  std::string category;
  std::string default_shortcut = {};
  std::function<bool(CommandContext &ctx)> execute = nullptr;
  std::function<bool(const CommandContext &ctx)> is_enabled = nullptr;
  // For its shortcut only (the command palette still offers it): whether a
  // key press goes to this command, or on to the next one bound to the same
  // keys and then to the focused editor or text field. E.g. undo's Ctrl+Z
  // only while the editor has the keyboard.
  std::function<bool(const CommandContext &ctx)> when = nullptr;
  // Its shortcut also works while the terminal has the keyboard. Otherwise
  // only Ctrl+Shift and Cmd shortcuts do there; the rest go to the shell.
  bool in_terminal = false;

  std::string GetDisplayLabel() const {
    std::string result;
    if (!category.empty()) {
      result += category + ": ";
    }
    result += title;
    if (!default_shortcut.empty()) {
      result += " (" + default_shortcut + ")";
    }
    return result;
  }
};
