#pragma once
#include "Capability.hpp"

// The QuickJS JavaScript runner (vendored/quickjs). A plugin script runs in its
// own context with the engine's built-ins and, once RegisterHostModules has run,
// the redactor.commands / redactor.editor host functions (QuickJsHostApi.cpp).
// There is no I/O and no modules from disk. console.log goes to the log.
// Promise jobs (then, async/await) run to completion after each load and call.
// A call that runs past max_script_ms stops with an error instead of freezing
// the UI.

#include "Basics/JsValue.hpp"
#include <chrono>
#include <string>
#include <vector>

struct QuickJsRunner {
  // In this order, so the context is freed before the runtime.
  JsRuntimeOwned rt;
  JsContextOwned ctx;
  std::string plugin_name;
  CapabilitySet capabilities;
  bool Has(Capability cap) const { return capabilities.Has(cap); }
  std::string last_error;
  int max_script_ms = 2000;
  std::chrono::steady_clock::time_point deadline;

  QuickJsRunner() = default;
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
  // Installs the global `redactor` object (commands, editor). Call after Init
  // and before LoadScript; the host decides when scripts get the host API.
  bool RegisterHostModules();

  void ArmDeadline();
  // Runs queued promise jobs until none are left. False on an uncaught error.
  bool RunPendingJobs();
};
