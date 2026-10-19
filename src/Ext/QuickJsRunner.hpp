#pragma once

// The QuickJS JavaScript runner (vendored/quickjs). Slice one: a plugin script
// runs in its own context with the engine's built-ins only, so there is no
// I/O, no modules from disk and no native code. console.log goes to the log.
// Promise jobs (then, async/await) run to completion after each load and call.
// A call that runs past max_script_ms stops with an error instead of freezing
// the UI.

#include <chrono>
#include <string>
#include <vector>

struct JSRuntime;
struct JSContext;

struct QuickJsRunner {
  JSRuntime *rt = nullptr;
  JSContext *ctx = nullptr;
  std::string plugin_name;
  std::vector<std::string> permissions;
  std::string last_error;
  int max_script_ms = 2000;
  std::chrono::steady_clock::time_point deadline;

  QuickJsRunner() = default;
  ~QuickJsRunner();
  QuickJsRunner(const QuickJsRunner &) = delete;
  QuickJsRunner &operator=(const QuickJsRunner &) = delete;

  bool Init(const std::string &name);
  bool LoadScript(const std::string &file_name, const std::string &source);
  bool CallEntry(const std::string &fn_name);
  bool CallEntryWithStrArgs(const std::string &fn_name, const std::vector<std::string> &args);
  // True when the script defines a global function of that name (no call made).
  bool HasEntry(const std::string &fn_name) const;
  // The value of a global, as a string ("" if it is absent or not a string).
  std::string GetGlobalString(const std::string &name) const;
  bool IsAlive() const { return ctx != nullptr; }

  void ArmDeadline();
  // Runs queued promise jobs until none are left. False on an uncaught error.
  bool RunPendingJobs();
};
