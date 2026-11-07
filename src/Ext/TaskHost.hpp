#pragma once

#include "Basics/AsyncJobPool.hpp"
#include "Basics/RefCnt.hpp"
#include "Basics/Types.hpp"
#include "AsyncHostQueue.hpp"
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
// A plugin must declare `permissions = ["tasks"]` (or `"process"`) and, the first time it
// submits a task in a session, the user must agree (ConsentGate).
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
  // The user's consent, asked at a plugin's first task (see ConsentGate). Null: nobody can be
  // asked, so tasks are refused.
  ConsentGate *consent = nullptr;

  TaskHost();
  ~TaskHost();

  // Declared in the manifest and not refused by the user.
  bool Permitted(const UmkaRunner &runner) const;
  bool Permitted(const LuaRunner &runner) const;
  // The user's answer to the consent prompt: what waited for it starts, or is refused.
  void Answer(const std::string &plugin, bool granted);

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
  using Queue = AsyncHostQueue<TaskRequest, TaskResult, int>;
  using Pending = Queue::Pending;

  // Answers are queued by the worker that ran the task.
  Queue queue{"Task", AnswerThread::WORKER};

  int next_task_id = 1;
  // Tasks submitted while the user was being asked.
  std::vector<Pending> waiting_for_consent;

  mutable std::mutex tasks_mutex;
  std::unordered_map<int, ProcessHandle> active_pids;
  std::unordered_map<int, bool> active_tasks;


  // Starts the task, parks it for the user's answer, or refuses it. Returns its id.
  int Dispatch(Pending pending);
  void Start(Pending pending);
};
