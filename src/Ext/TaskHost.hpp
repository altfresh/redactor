#pragma once

#include "Basics/AsyncJobPool.hpp"
#include "Basics/RefCnt.hpp"
#include "Basics/Types.hpp"
#include "UmkaRunner.hpp"

struct LuaRunner;
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(_WIN32)
using ProcessHandle = void *;
#else
#include <sys/types.h>
using ProcessHandle = pid_t;
#endif

// What tasks.um / redactor.tasks gives a plugin: spawn and manage background
// command execution without blocking the UI or frame renderer.
//
// A plugin must declare `permissions = ["tasks"]` (or `"process"`).
// Results come back on the main thread via `onTaskResult(taskId, exitCode, output)`
// (or Lua callbacks).
// Worker threads never touch an Umka heap or Lua state.

struct TaskRequest {
  int task_id = 0;
  std::string command;
  std::vector<std::string> args;
  std::string cwd;
  int timeout_ms = 30000; // default 30s timeout
  std::string input;      // what the program reads on stdin (nothing, if empty)
};

struct TaskResult {
  int task_id = 0;
  int exit_code = -1;
  bool timed_out = false;
  std::string output; // interleaved stdout & stderr
};

// A spawn request as a script gave it, already unmarshalled by a binding
// (Lua or Umka). Both bindings build their TaskRequest here, so the timeout
// rule lives in one place.
struct ScriptTaskSpec {
  std::string command;
  std::vector<std::string> args;
  std::string cwd;
  std::string input;
  long long timeout_ms = 0; // as the script gave it: <= 0 keeps the default
};

// Positive timeouts replace the 30 s default and are capped at 10 minutes.
TaskRequest MakeScriptTaskRequest(ScriptTaskSpec spec);

struct TaskHost {
  AsyncJobPool *pool = nullptr; // null: run inline (unit tests)
  // What the command "@umka" runs: the interpreter that ships with the app,
  // so a plugin can run Umka programs without anything being installed. Empty:
  // whatever `umka` the PATH has.
  std::string umka_cli;
  std::function<std::string(void *window)> cwd_of;

  TaskHost();
  ~TaskHost();

  bool Permitted(const UmkaRunner &runner) const;
  bool Permitted(const LuaRunner &runner) const;

  int Submit(const RefCnt<UmkaRunner> &runner, void *window, TaskRequest request);
  int Submit(const RefCnt<LuaRunner> &runner, void *window, TaskRequest request, int lua_cb_ref = -1);

  bool Cancel(int task_id);
  bool IsRunning(int task_id) const;

  void Reload(const std::string &plugin);
  void ForgetWindow(void *window);

  using Deliver = std::function<void(const RefCnt<UmkaRunner> &, const TaskResult &)>;
  using DeliverLua = std::function<void(const RefCnt<LuaRunner> &, const TaskResult &, int lua_cb_ref)>;
  void Pump(void *window, const Deliver &deliver, const DeliverLua &deliver_lua = {});

private:
  struct Pending {
    WeakRef<UmkaRunner> runner;
    WeakRef<LuaRunner> lua_runner;
    std::string plugin;
    U64 generation = 0;
    void *window = nullptr;
    TaskRequest request;
    int lua_cb_ref = -1;
  };

  struct Answered {
    Pending from;
    TaskResult result;
  };

  struct Queue {
    std::vector<Answered> answered;
  };

  RefCnt<Queue> queue;
  std::unordered_map<std::string, U64> generations;
  bool delivering = false;
  int next_task_id = 1;

  mutable std::mutex tasks_mutex;
  std::unordered_map<int, ProcessHandle> active_pids;
  std::unordered_map<int, bool> active_tasks;

  mutable std::mutex queue_mutex;

  void Start(Pending pending);
  void Finish(Pending pending, TaskResult result);
  U64 Generation(const std::string &plugin) const;
};
