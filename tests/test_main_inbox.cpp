#include "test_common.hpp"
#include "Basics/MainInbox.hpp"
#include <atomic>
#include <thread>
#include <vector>

// Posts from several threads all run at the next Drain, each thread's in the
// order it posted them.
void test_main_inbox_posts_from_threads_run_in_order()
{
  MainInbox inbox;
  constexpr int THREADS = 4, EACH = 500;
  std::vector<std::vector<int>> seen(THREADS);
  std::vector<std::thread> threads;
  for (int t = 0; t < THREADS; t++) {
    threads.emplace_back([&inbox, &seen, t] {
      for (int i = 0; i < EACH; i++) {
        assert(!inbox.IsMainThread());
        bool posted = inbox.Post([&seen, &inbox, t, i] {
          assert(inbox.IsMainThread());
          seen[t].push_back(i);
        });
        assert(posted);
      }
    });
  }
  for (std::thread &th : threads) th.join();
  for (auto &s : seen) assert(s.empty()); // nothing runs before Drain
  assert(inbox.Pending() == THREADS * EACH);

  assert(inbox.Drain() == THREADS * EACH);
  for (auto &s : seen) {
    assert(s.size() == EACH);
    for (int i = 0; i < EACH; i++) assert(s[i] == i);
  }
  assert(inbox.Drain() == 0);
}
REGISTER_TEST(test_main_inbox_posts_from_threads_run_in_order);

// What a task posts runs at the next Drain, not in the one running it.
void test_main_inbox_post_during_drain_waits()
{
  MainInbox inbox;
  int runs = 0;
  std::function<void()> again;
  again = [&] {
    runs++;
    inbox.Post(again); // would never end if it ran in the same Drain
  };
  inbox.Post(again);
  assert(inbox.Drain() == 1 && runs == 1);
  assert(inbox.Pending() == 1);
  assert(inbox.Drain() == 1 && runs == 2);

  // A nested Drain from a task does nothing.
  MainInbox other;
  size_t nested = 99;
  other.Post([&] { nested = other.Drain(); });
  other.Post([] {});
  assert(other.Drain() == 2 && nested == 0);
}
REGISTER_TEST(test_main_inbox_post_during_drain_waits);

// A task posted for an owner is skipped once the owner's gone.
void test_main_inbox_skips_released_owner()
{
  struct Owner { int hits = 0; };
  MainInbox inbox;
  RefCnt<Owner> kept = RefCnt<Owner>::Make();
  RefCnt<Owner> released = RefCnt<Owner>::Make();
  bool released_ran = false;
  inbox.Post(WeakRef<Owner>(kept), [](Owner &o) { o.hits++; });
  inbox.Post(WeakRef<Owner>(released), [&](Owner &) { released_ran = true; });
  released = RefCnt<Owner>();
  assert(inbox.Drain() == 2);
  assert(kept->hits == 1 && !released_ran);
}
REGISTER_TEST(test_main_inbox_skips_released_owner);

// Close drops what's waiting and makes later Posts no-ops.
void test_main_inbox_close_drops_tasks()
{
  MainInbox inbox;
  bool ran = false;
  RefCnt<int> captured = RefCnt<int>::Make(1);
  WeakRef<int> watch(captured);
  inbox.Post([&ran, captured] { ran = true; });
  captured = RefCnt<int>();
  inbox.Close();
  assert(!watch.Lock()); // the dropped task's captures are freed by Close
  assert(inbox.IsClosed() && inbox.Pending() == 0);
  assert(!inbox.Post([&ran] { ran = true; }));
  std::thread([&] { assert(!inbox.Post([&ran] { ran = true; })); }).join();
  assert(inbox.Drain() == 0 && !ran);

  // Close from a task drops the rest of that batch.
  MainInbox second;
  int count = 0;
  second.Post([&] { count++; second.Close(); });
  second.Post([&] { count++; });
  assert(second.Drain() == 1 && count == 1);
}
REGISTER_TEST(test_main_inbox_close_drops_tasks);

// A worker sees the main thread's Cancel; a cancelled task is skipped.
void test_main_inbox_cancel_token()
{
  MainInbox inbox;
  CancelToken token;
  CancelToken copy = token;
  std::atomic<bool> worker_started{false};
  std::atomic<int> spins{0};
  std::thread worker([copy, &worker_started, &spins] {
    worker_started = true;
    while (!copy.IsCancelled()) {
      spins++;
      std::this_thread::yield();
    }
  });
  while (!worker_started) std::this_thread::yield();
  assert(!token.IsCancelled());
  token.Cancel();
  worker.join(); // returns only because the worker saw the flag
  assert(copy.IsCancelled());

  bool live_ran = false, cancelled_ran = false;
  CancelToken live;
  inbox.Post(live, [&] { live_ran = true; });
  inbox.Post(token, [&] { cancelled_ran = true; });
  assert(inbox.Drain() == 2);
  assert(live_ran && !cancelled_ran);
}
REGISTER_TEST(test_main_inbox_cancel_token);

// The wake hook is called for each Post, from the posting thread; not after Close.
void test_main_inbox_wake_hook()
{
  MainInbox inbox;
  std::atomic<int> wakes{0};
  inbox.SetWake([](void *ctx) { (*(std::atomic<int> *)ctx)++; }, &wakes);
  inbox.Post([] {});
  std::thread([&] { inbox.Post([] {}); }).join();
  assert(wakes == 2);
  inbox.Close();
  inbox.Post([] {});
  assert(wakes == 2);
}
REGISTER_TEST(test_main_inbox_wake_hook);

// The thread it's bound to is the main thread.
void test_main_inbox_binds_thread()
{
  MainInbox inbox;
  assert(inbox.IsMainThread());
  bool bound_elsewhere = false;
  std::thread([&] {
    inbox.BindToCurrentThread();
    bound_elsewhere = inbox.IsMainThread();
  }).join();
  assert(bound_elsewhere && !inbox.IsMainThread());
  inbox.BindToCurrentThread();
  assert(inbox.IsMainThread());
}
REGISTER_TEST(test_main_inbox_binds_thread);
