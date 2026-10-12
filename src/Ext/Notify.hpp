#pragma once

#include <functional>
#include <string>

// Where the notifyInfo / notifyWarning / notifyError calls of Umka and Lua
// plugins go: the app sets `hook` to show a toast. Unset (tests, headless),
// they only reach the log.
namespace ExtNotify {

enum class Level { INFO, WARN, FAILED };

using Hook = std::function<void(Level level, const std::string &title, const std::string &message)>;

inline Hook &GetHook()
{
  static Hook hook;
  return hook;
}

inline void Send(Level level, const std::string &title, const std::string &message)
{
  if (GetHook()) GetHook()(level, title, message);
}

} // namespace ExtNotify
