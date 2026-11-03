#pragma once

#include "MainInbox.hpp"
#include <functional>
#include <future>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

struct AsyncJobPool {
  using Task = std::function<void()>;

  std::vector<std::thread> workers;
  std::queue<Task> task_queue;
  std::mutex queue_mutex;
  std::condition_variable cv;
  bool stop = false;
  // Where completions go: it must outlive the pool (a running task posts
  // to it until the workers are joined).
  MainInbox &inbox;

  AsyncJobPool(MainInbox &inbox, size_t thread_count = 0);
  // Stop()s it.
  ~AsyncJobPool();

  // Waits for the tasks already running and drops the ones still queued;
  // later Enqueues do nothing. For an owner that must know no task is still
  // running before it frees what they use (RedactorApp's destructor), not
  // just when the pool itself goes. Not from a worker. Again: no-op.
  void Stop();

  // Runs `task` on a worker, then posts `on_complete_main_thread` (if any)
  // to the inbox: it runs once, at the inbox's next Drain on the main thread.
  void Enqueue(Task task, std::function<void()> on_complete_main_thread = nullptr);
  size_t PendingTasks();
};
