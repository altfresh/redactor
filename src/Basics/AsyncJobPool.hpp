#pragma once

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

  std::queue<std::function<void()>> main_thread_callbacks;
  std::mutex main_thread_mutex;

  AsyncJobPool(size_t thread_count = 0);
  // Waits for the tasks already running; drops the ones still queued.
  ~AsyncJobPool();

  void Enqueue(Task task, std::function<void()> on_complete_main_thread = nullptr);
  void ProcessMainThreadCallbacks();
  size_t PendingTasks();
};
