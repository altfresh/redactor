#pragma once
#include "umka_api.h"
#include <string>
#include <vector>

// Thin RAII wrapper around the real Umka interpreter (vendored/umka), used
// to compile and run a single plugin's .um script.
//
// Usage:
//   UmkaRunner runner;
//   runner.Init("main.um", script_source);
//   runner.AddModule("commands.um", "fn log*(message: str)\n");
//   runner.AddFunc("log", &MyLogTrampoline);
//   runner.Compile();
//   runner.CallEntry("someExportedFn");
//
// A script is sandboxed: it cannot touch the real filesystem or load native
// libraries (see Init()) — the only way it can affect the outside world is
// through functions explicitly bound with AddFunc.
// One argument of a host-to-script call (see CallEntryWithArgs).
struct UmkaArg {
  bool is_int = false;
  long long i = 0;
  std::string s;

  static UmkaArg Str(std::string value) { UmkaArg a; a.s = std::move(value); return a; }
  static UmkaArg Int(long long value) { UmkaArg a; a.is_int = true; a.i = value; return a; }
};

struct UmkaRunner {
  Umka *umka = nullptr;
  // Who this script is and what its manifest asked for (`permissions = [...]`),
  // set by ExtHost before the host modules are registered. Host functions that
  // reach outside the editor look here, never at anything the script says.
  std::string plugin_name;
  std::vector<std::string> permissions;
  bool HasPermission(const std::string &name) const {
    for (const std::string &p : permissions) if (p == name) return true;
    return false;
  }
  bool compiled = false;
  bool compile_attempted = false;
  std::string last_error;

  UmkaRunner() = default;
  // Guarantees Compile() has run at least once before freeing the
  // interpreter, even if the caller never called it — the vendored Umka
  // library's own teardown otherwise crashes on an uncompiled instance.
  ~UmkaRunner();
  UmkaRunner(const UmkaRunner &) = delete;
  UmkaRunner &operator=(const UmkaRunner &) = delete;

  // Allocates the interpreter instance and feeds it the main script source.
  // Must be called before AddModule/AddFunc/Compile.
  bool Init(const std::string &file_name, const std::string &source);

  // Registers a module of external (host-implemented) function signatures,
  // e.g. "fn log*(message: str)\n" — a declaration with no body. The script
  // can then `import "<module_file_name>"` and call it.
  bool AddModule(const std::string &module_file_name, const std::string &module_source);

  // Binds the C++ implementation for a function previously declared via
  // AddModule. `name` must match the declared identifier exactly.
  bool AddFunc(const std::string &name, UmkaExternFunc fn);

  // Compiles the main script plus all registered modules. Must be called
  // after all AddModule/AddFunc calls. Returns false and sets last_error on
  // a compile error.
  bool Compile();

  // Calls a no-argument, no-return top-level function exported from the
  // main script (this is the shape plugin command entry points use).
  // Returns false and sets last_error on failure (not found, or a runtime
  // error/panic during execution).
  bool CallEntry(const std::string &fn_name);

  // Calls a top-level function exported from the main script that takes
  // `args.size()` string parameters and returns nothing — the shape
  // ui.um's showModal result-callback convention uses (fn(id: str,
  // value: str)). Fails (false, last_error set) if the function isn't
  // found or doesn't take exactly that many parameters, so a plugin's
  // mis-typed callback signature can't write past its real parameter
  // slots.
  bool CallEntryWithStrArgs(const std::string &fn_name, const std::vector<std::string> &args);

  // The same for any mix of str and int parameters, like github.um's
  // `fn onGithubResult*(kind: str, reqId: int, payload: str)`. The argument
  // count must match; the types are the caller's to get right (Umka can't say).
  bool CallEntryWithArgs(const std::string &fn_name, const std::vector<UmkaArg> &args);

  // True when the main script exports a function of that name (no call made).
  bool HasEntry(const std::string &fn_name) const;

  bool IsAlive() const;
};
