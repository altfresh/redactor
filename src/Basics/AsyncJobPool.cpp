#include "AsyncJobPool.hpp"
#include "Threads.hpp"
#include <algorithm>

AsyncJobPool::AsyncJobPool(size_t thread_count)
{
#ifdef REDACTOR_NO_THREADS
  // No workers: Enqueue runs tasks inline.
  (void)thread_count;
  return;
#endif

  if (thread_count == 0) {
    unsigned int hw = std::thread::hardware_concurrency();
    thread_count = hw > 1 ? (hw > 4 ? 4 : hw - 1) : 1;
  }

  for (size_t i = 0; i < thread_count; ++i) {
    workers.emplace_back([this]() {
      while (true) {
        Task task;
        {
          std::unique_lock<std::mutex> lock(this->queue_mutex);
          this->cv.wait(lock, [this]() {
            return this->stop || !this->task_queue.empty();
          });

          // Stopping drops the tasks not yet started: what they'd use may
          // already be going away with the pool's owner.
          if (this->stop) {
            return;
          }

          task = std::move(this->task_queue.front());
          this->task_queue.pop();
        }

        if (task) {
          task();
        }
      }
    });
  }
}

AsyncJobPool::~AsyncJobPool()
{
  std::queue<Task> dropped; // freed after the lock is released
  {
    std::unique_lock<std::mutex> lock(queue_mutex);
    stop = true;
    dropped.swap(task_queue);
  }
  cv.notify_all();

  for (std::thread &worker : workers) {
    if (worker.joinable()) {
      worker.join();
    }
  }
}

void AsyncJobPool::Enqueue(Task task, std::function<void()> on_complete_main_thread)
{
  if (!task) return;

#ifdef REDACTOR_NO_THREADS
  // Run the task right here. The completion callback still goes through
  // ProcessMainThreadCallbacks, so it fires at the same point in the frame
  // as it does when a worker thread finishes the task.
  task();
  if (on_complete_main_thread) {
    std::lock_guard<std::mutex> lock(main_thread_mutex);
    main_thread_callbacks.push(std::move(on_complete_main_thread));
  }
  return;
#endif

  {
    std::unique_lock<std::mutex> lock(queue_mutex);
    if (stop) return;

    if (on_complete_main_thread) {
      task_queue.push([this, work = std::move(task), cb = std::move(on_complete_main_thread)]() {
        work();
        std::lock_guard<std::mutex> main_lock(this->main_thread_mutex);
        this->main_thread_callbacks.push(cb);
      });
    } else {
      task_queue.push(std::move(task));
    }
  }
  cv.notify_one();
}

void AsyncJobPool::ProcessMainThreadCallbacks()
{
  std::queue<std::function<void()>> callbacks_to_run;
  {
    std::lock_guard<std::mutex> lock(main_thread_mutex);
    callbacks_to_run.swap(main_thread_callbacks);
  }

  while (!callbacks_to_run.empty()) {
    auto cb = std::move(callbacks_to_run.front());
    callbacks_to_run.pop();
    if (cb) {
      cb();
    }
  }
}

size_t AsyncJobPool::PendingTasks()
{
  std::unique_lock<std::mutex> lock(queue_mutex);
  return task_queue.size();
}
