#pragma once

#include <functional>
#include <string>
#include <string_view>

struct RedactorWindow;

struct CommandContext {
  RedactorWindow *window = nullptr;

  // Headless/test contexts construct with no window rather than binding a
  // reference to a dereferenced null pointer, which is undefined behavior
  // even when the reference is never actually read through.
  CommandContext() = default;
  CommandContext(RedactorWindow &w) : window(&w) {}
};

struct Command {
  std::string id;
  std::string title;
  std::string category;
  std::string default_shortcut;
  std::function<bool(CommandContext &ctx)> execute;
  std::function<bool(const CommandContext &ctx)> is_enabled = nullptr;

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
