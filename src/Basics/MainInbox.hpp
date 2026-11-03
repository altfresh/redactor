#pragma once

// The one way back to the main thread: background work Posts a task, and the
// main loop runs the tasks once a frame (Drain). Owned by the app
// (RedactorApp::main_inbox); a test may make its own.

#include "RefCnt.hpp"
#include <atomic>
#include <cstddef>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

// Asks background work to stop early. Copies share one flag: the side that
// started the work keeps one to Cancel(), the worker checks IsCancelled().
// Any thread.
struct CancelToken
{
  struct Flag
  {
    std::atomic<bool> cancelled{false};
  };
  RefCnt<Flag> flag = RefCnt<Flag>::Make();

  void Cancel() const { flag->cancelled.store(true, std::memory_order_release); }
  bool IsCancelled() const { return flag->cancelled.load(std::memory_order_acquire); }
};

struct MainInbox
{
  using Task = std::function<void()>;
  // Called (outside the lock) after each successful Post, from the posting
  // thread, so a loop that sleeps until an event can be woken.
  using WakeFn = void (*)(void *ctx);

  // Bound to the thread that makes it; BindToCurrentThread moves that.
  MainInbox();
  // Close()s it: the tasks still waiting are dropped, never run.
  ~MainInbox();
  MainInbox(const MainInbox &) = delete;
  MainInbox &operator=(const MainInbox &) = delete;

  // Any thread. Queues `task` for the next Drain. False (and `task` dropped)
  // once the inbox is closed.
  bool Post(Task task);

  // Any thread. Runs `fn` with the owner at Drain, if the owner is still
  // there then; skipped if its last RefCnt is gone by then.
  template <typename T, typename Fn>
  bool Post(WeakRef<T> owner, Fn fn)
  {
    return this->Post([owner = std::move(owner), fn = std::move(fn)]() mutable {
      RefCnt<T> alive = owner.Lock();
      if (alive) fn(*alive);
    });
  }

  // Any thread. Skipped at Drain if `token` was cancelled by then.
  bool Post(CancelToken token, Task task);

  // Main thread only. Runs the tasks posted so far, in the order they were
  // posted (FIFO per posting thread), outside the lock: a task may Post, and
  // what it posts runs at the next Drain, not this one. Close() from a task
  // drops the rest of the batch. A nested Drain (from a task) does nothing.
  // Returns how many tasks ran.
  size_t Drain();

  // Main thread. Drops the tasks still waiting and makes later Posts no-ops
  // (they return false). For shutdown: closed before what the tasks capture
  // is torn down, so a worker finishing late has nowhere to deliver to.
  // The inbox itself must still outlive every thread that may Post to it.
  void Close();
  bool IsClosed() const;

  // Any thread. How many tasks wait for the next Drain.
  size_t Pending() const;

  // Main thread, before work starts posting. Null: no wake-up.
  void SetWake(WakeFn fn, void *ctx);

  // The thread Drain must run on.
  void BindToCurrentThread();
  bool IsMainThread() const;
  // asserts IsMainThread()
  void AssertMainThread() const;

private:
  mutable std::mutex mtx;
  std::vector<Task> tasks;
  bool closed = false;
  WakeFn wake = nullptr;
  void *wake_ctx = nullptr;
  bool draining = false; // main thread only
  std::atomic<std::thread::id> main_thread;
};
