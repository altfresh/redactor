#pragma once

#include <functional>
#include <string>
#include <string_view>

struct Redactor;
struct RedactorWindow;

// Temporary compatibility wrapper
struct CommandContext {
  RedactorWindow *window = nullptr;

  CommandContext(RedactorWindow &w) : window(&w) {}

  // Temporary: stub for old Redactor-based code during transition
  CommandContext(Redactor &) : window(nullptr) {
    // Old Redactor is deprecated - commands should use RedactorWindow
  }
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
