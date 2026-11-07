#include "AsyncJobPool.hpp"
#include "Threads.hpp"
#include <algorithm>

AsyncJobPool::AsyncJobPool(MainInbox &main_inbox, size_t thread_count) : inbox(main_inbox)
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
  this->Stop();
}

void AsyncJobPool::Stop()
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
  workers.clear();
}

void AsyncJobPool::Enqueue(Task task, std::function<void()> on_complete_main_thread)
{
  if (!task) return;

#ifdef REDACTOR_NO_THREADS
  // Run the task right here. The completion still goes through the inbox,
  // so it runs at the same point in the frame as when a worker finishes it.
  task();
  if (on_complete_main_thread) inbox.Post(std::move(on_complete_main_thread));
  return;
#endif

  {
    std::unique_lock<std::mutex> lock(queue_mutex);
    if (stop) return;

    if (on_complete_main_thread) {
      task_queue.push([this, work = std::move(task), cb = std::move(on_complete_main_thread)]() mutable {
        work();
        this->inbox.Post(std::move(cb));
      });
    } else {
      task_queue.push(std::move(task));
    }
  }
  cv.notify_one();
}

size_t AsyncJobPool::PendingTasks()
{
  std::unique_lock<std::mutex> lock(queue_mutex);
  return task_queue.size();
}
