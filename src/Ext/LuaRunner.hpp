#pragma once
#include <chrono>
#include <string>
#include <vector>
#include "Basics/Owned.hpp"
#include "Basics/RefCnt.hpp"

struct lua_State;
extern "C" void lua_close(lua_State *L);

// Thin RAII wrapper around the embedded Lua 5.4 interpreter (vendored/lua).
//
// Usage:
//   LuaRunner runner;
//   runner.Init("sort-lines");
//   runner.RegisterHostModules();
//   runner.LoadScript("main.lua", script_source);
//   runner.CallEntry("sortSelection");
//
// Plugins run sandboxed: no io/debug libraries, no dofile/loadfile, no way to
// load native code, and os only has time/clock/date/difftime. Each call into
// the script (loading it, an entry point) may run for max_script_ms of
// wall-clock time; past that it stops with an error instead of freezing the UI.
struct LuaRunner {
  Owned<lua_State *, lua_close> L;
  std::string plugin_name;
  std::vector<std::string> permissions;
  bool HasPermission(const std::string &name) const {
    for (const std::string &p : permissions) if (p == name) return true;
    return false;
  }
  std::string last_error;
  int max_script_ms = 2000;
  std::chrono::steady_clock::time_point deadline;
  WeakRef<LuaRunner> self_ref;

  LuaRunner() = default;
  ~LuaRunner();
  LuaRunner(const LuaRunner &) = delete;
  LuaRunner &operator=(const LuaRunner &) = delete;

  bool Init(const std::string &name);
  bool LoadScript(const std::string &file_name, const std::string &source);
  bool CallEntry(const std::string &fn_name);
  bool CallEntryWithStrArgs(const std::string &fn_name, const std::vector<std::string> &args);
  bool CallGitResult(const std::string &kind, int req_id, const std::string &payload);
  bool CallGithubResult(const std::string &kind, int req_id, const std::string &payload);
  bool CallTaskResult(int task_id, int exit_code, const std::string &output, int lua_cb_ref = -1);
  struct EventCallbackRef {
    int kind = 0;
    int lua_ref = -1;
  };
  std::vector<EventCallbackRef> event_callbacks;
  bool CallDocumentEvent(int kind, const std::string &path);
  // events.on_key listeners: each is called with a key name such as "ctrl+s".
  static constexpr int KEY_EVENT_KIND = 100;
  bool CallKeyEvent(const std::string &key);
  void ClearGlobal(const std::string &name);
  // True when the script exports a function of that name (no call made).
  bool HasEntry(const std::string &fn_name) const;
  bool IsAlive() const { return L != nullptr; }

  bool RegisterHostModules();

  // Starts the clock for the next call into the script.
  void ArmDeadline();
};
