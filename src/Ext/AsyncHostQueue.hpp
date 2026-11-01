#pragma once

// The machinery the hosts that run work for a plugin share (git, github, tasks): the requests
// on their way, the answers queued for the main thread, a generation per plugin that a reload
// bumps, and the flag that keeps a delivery from re-entering Pump.
//
// A request's answer is dropped on delivery when either its plugin has been reloaded (the
// generation no longer matches) or its runner is gone (the WeakRef no longer locks). Both checks
// stay: a runner can outlive a reload, and a reloaded plugin's old runner can be gone already.
//
// What a host supplies, and nothing else:
//   - Request, Result: what it asks and what it gets back.
//   - Work: `void(Result &out, const Request &)`, run on a worker (or inline without a pool).
//   - AnswerThread: whether the answer is queued by the job on the worker, or by the pool's
//     completion callback on the main thread. The difference is when the answer appears, so
//     each host keeps its own.
//   - a label for the log lines.
//   - Extra: state a Pending carries for the host (tasks' Lua callback reference). NoExtra if none.

#include "Basics/AsyncJobPool.hpp"
#include "Basics/RefCnt.hpp"
#include "Doctor/Doctor.hpp"
#include "LuaRunner.hpp"
#include "UmkaRunner.hpp"
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

enum class AnswerThread
{
  WORKER,      // the job queues its own answer, under the queue's lock
  MAIN_THREAD, // the pool's completion callback queues it, on the main thread
};

struct NoExtra
{
};

template <typename Request, typename Result, typename Extra = NoExtra>
class AsyncHostQueue
{
public:
  struct Pending
  {
    WeakRef<UmkaRunner> runner;
    WeakRef<LuaRunner> lua_runner;
    std::string plugin;
    U64 generation = 0;
    void *window = nullptr;
    Request request;
    Extra extra{};
  };
  struct Answered
  {
    Pending from;
    Result result;
  };

  using Work = std::function<void(Result &out, const Request &request)>;
  using Deliver = std::function<void(const RefCnt<UmkaRunner> &, const Result &)>;
  using DeliverLua = std::function<void(const RefCnt<LuaRunner> &, const Result &, const Pending &)>;

  AsyncHostQueue(const char *log_label, AnswerThread answer_thread)
    : label(log_label), answers(answer_thread), queue(RefCnt<Queue>::Make()) {}

  // The request of a plugin's runner, made now: it belongs to the plugin's current generation.
  auto NewPending(const RefCnt<UmkaRunner> &runner, void *window, Request request) const -> Pending
  {
    Pending pending;
    pending.runner = runner;
    pending.plugin = runner->plugin_name;
    pending.generation = Generation(pending.plugin);
    pending.window = window;
    pending.request = std::move(request);
    return pending;
  }
  auto NewPending(const RefCnt<LuaRunner> &runner, void *window, Request request) const -> Pending
  {
    Pending pending;
    pending.lua_runner = runner;
    pending.plugin = runner->plugin_name;
    pending.generation = Generation(pending.plugin);
    pending.window = window;
    pending.request = std::move(request);
    return pending;
  }

  // Runs `work` for the request, on the pool or inline without one, and queues its answer.
  void Start(AsyncJobPool *pool, Pending pending, const Work &work)
  {
    RefCnt<Queue> sink = queue;
    if (answers == AnswerThread::WORKER) {
      auto run = [sink, pending, work]() mutable {
        Result result;
        work(result, pending.request);
        Push(*sink, std::move(pending), std::move(result));
      };
      if (pool) {
        pool->Enqueue(run);
      } else {
        run();
      }
      return;
    }
    RefCnt<Job> job = RefCnt<Job>::Make();
    auto run = [job, pending, work]() { work(job->result, pending.request); };
    auto done = [sink, job, pending]() { Push(*sink, pending, job->result); };
    if (pool) {
      pool->Enqueue(run, done);
    } else {
      run();
      done();
    }
  }

  // An answer known without running anything (a refusal, say).
  void Finish(Pending pending, Result result) { Push(*queue, std::move(pending), std::move(result)); }

  // The plugin was reloaded: answers still on their way are for the old script.
  void Reload(const std::string &plugin) { generations[plugin] = Generation(plugin) + 1; }

  // The window is closing: its answers are dropped.
  void ForgetWindow(void *window)
  {
    std::lock_guard<std::mutex> lock(queue->mutex);
    std::erase_if(queue->answered, [&](const Answered &a) { return a.from.window == window; });
  }

  // Hands each answer waiting for `window` to `deliver`, unless its plugin was reloaded or is gone.
  // `deliver` isn't called re-entrantly: a Pump from inside a delivery does nothing.
  void Pump(void *window, const Deliver &deliver, const DeliverLua &deliver_lua)
  {
    if (delivering) return;
    delivering = true;

    std::vector<Answered> mine;
    {
      std::lock_guard<std::mutex> lock(queue->mutex);
      for (auto it = queue->answered.begin(); it != queue->answered.end();) {
        if (it->from.window == window) {
          mine.push_back(std::move(*it));
          it = queue->answered.erase(it);
        } else {
          ++it;
        }
      }
    }

    for (Answered &answer : mine) {
      if (answer.from.generation != Generation(answer.from.plugin)) {
        Doctor::LogWarning("%s answer for plugin '%s' dropped: plugin was reloaded or is gone", label, answer.from.plugin.c_str());
        continue;
      }
      if (RefCnt<UmkaRunner> runner = answer.from.runner.Lock()) {
        if (deliver) deliver(runner, answer.result);
        continue;
      }
      if (RefCnt<LuaRunner> lua_runner = answer.from.lua_runner.Lock()) {
        if (deliver_lua) deliver_lua(lua_runner, answer.result, answer.from);
        continue;
      }
      Doctor::LogWarning("%s answer for plugin '%s' dropped: plugin runner is gone", label, answer.from.plugin.c_str());
    }

    delivering = false;
  }

  auto Generation(const std::string &plugin) const -> U64
  {
    auto it = generations.find(plugin);
    return it == generations.end() ? 0 : it->second;
  }

private:
  struct Queue
  {
    std::mutex mutex;
    std::vector<Answered> answered;
  };
  struct Job
  {
    Result result;
  };

  const char *label;
  AnswerThread answers;
  RefCnt<Queue> queue; // shared with the jobs in flight, which may outlive the host
  std::unordered_map<std::string, U64> generations;
  bool delivering = false;

  static void Push(Queue &q, Pending pending, Result result)
  {
    std::lock_guard<std::mutex> lock(q.mutex);
    q.answered.push_back({std::move(pending), std::move(result)});
  }
};
