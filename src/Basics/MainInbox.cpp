#include "MainInbox.hpp"
#include "Defer.hpp"
#include <cassert>

MainInbox::MainInbox() : main_thread(std::this_thread::get_id()) {}

MainInbox::~MainInbox()
{
  this->Close();
}

bool MainInbox::Post(Task task)
{
  if (!task) return false;
  WakeFn fn = nullptr;
  void *ctx = nullptr;
  {
    std::lock_guard<std::mutex> lock(this->mtx);
    if (this->closed) return false; // `task` is freed on return, unlocked
    this->tasks.push_back(std::move(task));
    fn = this->wake;
    ctx = this->wake_ctx;
  }
  if (fn) fn(ctx);
  return true;
}

bool MainInbox::Post(CancelToken token, Task task)
{
  if (!task) return false;
  return this->Post([token = std::move(token), task = std::move(task)]() {
    if (!token.IsCancelled()) task();
  });
}

size_t MainInbox::Drain()
{
  this->AssertMainThread();
  if (this->draining) return 0;
  std::vector<Task> batch;
  {
    std::lock_guard<std::mutex> lock(this->mtx);
    if (this->closed) return 0;
    batch.swap(this->tasks);
  }
  this->draining = true;
  Defer done([this] { this->draining = false; }); // a task may throw
  size_t ran = 0;
  for (Task &task : batch) {
    if (this->IsClosed()) break;
    task();
    task = nullptr; // its captures go now, not at the end of the batch
    ran++;
  }
  return ran;
}

void MainInbox::Close()
{
  std::vector<Task> dropped; // freed unlocked: a task's captures may Post
  {
    std::lock_guard<std::mutex> lock(this->mtx);
    this->closed = true;
    dropped.swap(this->tasks);
  }
}

bool MainInbox::IsClosed() const
{
  std::lock_guard<std::mutex> lock(this->mtx);
  return this->closed;
}

size_t MainInbox::Pending() const
{
  std::lock_guard<std::mutex> lock(this->mtx);
  return this->tasks.size();
}

void MainInbox::SetWake(WakeFn fn, void *ctx)
{
  std::lock_guard<std::mutex> lock(this->mtx);
  this->wake = fn;
  this->wake_ctx = ctx;
}

void MainInbox::BindToCurrentThread()
{
  this->main_thread.store(std::this_thread::get_id());
}

bool MainInbox::IsMainThread() const
{
  return std::this_thread::get_id() == this->main_thread.load();
}

void MainInbox::AssertMainThread() const
{
  assert(this->IsMainThread() && "MainInbox: main thread only");
}
