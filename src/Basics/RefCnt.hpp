#pragma once
#include <utility>
#include <cstdlib>
#include <atomic>
#include <new>
#include <initializer_list>
#include <type_traits>
#include <vector>
#include <string>

// The counts at the head of every RefCnt's block. They don't depend on T, so a
// WeakRef can be copied and destroyed where T is only declared.
struct RefCntCounts {
  std::atomic<int> count; // strong references (RefCnt)
  // Weak references (WeakRef), plus one held by the strong ones together, so
  // the block outlives its value for as long as any WeakRef can still look at it.
  std::atomic<int> weak;
  void *allocation; // what RefCnt::Make malloc'd, to free

  // Drops one weak reference; frees the block (value already destroyed) on the last.
  void ReleaseWeak() {
    if (weak.fetch_sub(1, std::memory_order_acq_rel) == 1) {
      free(allocation);
    }
  }
};

template <typename T>
struct RefCnt {
  struct ControlBlock : RefCntCounts {
    T value;

    template <typename... Args>
    ControlBlock(Args&&... args) : RefCntCounts{{1}, {1}, this}, value(std::forward<Args>(args)...) {}
  };

  ControlBlock* cb;

  RefCnt() : cb(nullptr) {}

  // Copy semantics
  RefCnt(const RefCnt& other) : cb(other.cb) {
    if (cb) {
      cb->count.fetch_add(1, std::memory_order_relaxed);
    }
  }
  
  // The assignments take the new value before releasing the old one, which
  // may be what keeps `other` alive (node = node->next).
  RefCnt& operator=(const RefCnt& other) {
    if (this != &other) {
      ControlBlock* incoming = other.cb;
      if (incoming) {
        incoming->count.fetch_add(1, std::memory_order_relaxed);
      }
      ControlBlock* old = cb;
      cb = incoming;
      ReleaseBlock(old);
    }
    return *this;
  }

  // Move semantics
  RefCnt(RefCnt&& other) noexcept : cb(other.cb) {
    other.cb = nullptr;
  }
  
  RefCnt& operator=(RefCnt&& other) noexcept {
    if (this != &other) {
      ControlBlock* old = cb;
      cb = other.cb;
      other.cb = nullptr;
      ReleaseBlock(old);
    }
    return *this;
  }

  // Value semantics
  RefCnt(T val) : cb(nullptr) {
    *this = Make(std::move(val));
  }

  template <typename E, typename = std::enable_if_t<std::is_constructible_v<T, std::initializer_list<E>>>>
  RefCnt(std::initializer_list<E> list) : cb(nullptr) {
    *this = Make(list);
  }

  template <typename U = T, typename = std::enable_if_t<std::is_same_v<U, std::vector<std::string>>>>
  RefCnt(std::initializer_list<const char*> list) : cb(nullptr) {
    *this = Make(std::vector<std::string>(list.begin(), list.end()));
  }

  RefCnt& operator=(T val) {
    *this = Make(std::move(val));
    return *this;
  }

  template <typename E, typename = std::enable_if_t<std::is_constructible_v<T, std::initializer_list<E>>>>
  RefCnt& operator=(std::initializer_list<E> list) {
    *this = Make(list);
    return *this;
  }

  template <typename U = T, typename = std::enable_if_t<std::is_same_v<U, std::vector<std::string>>>>
  RefCnt& operator=(std::initializer_list<const char*> list) {
    *this = Make(std::vector<std::string>(list.begin(), list.end()));
    return *this;
  }

  ~RefCnt() {
    Release();
  }

  // Empties this one first: the value's destructor may reach it again.
  void Release() {
    ControlBlock* old = cb;
    cb = nullptr;
    ReleaseBlock(old);
  }

  static void ReleaseBlock(ControlBlock* block) {
    if (block && block->count.fetch_sub(1, std::memory_order_acq_rel) == 1) {
      block->value.~T();
      block->ReleaseWeak(); // the strong references' share
    }
  }

  T* get() const { return cb ? &cb->value : nullptr; }
  T* operator->() const { return get(); }
  T& operator*() const { return *get(); }

  operator bool() const { return cb != nullptr; }

  friend bool operator==(const RefCnt<T>& a, const RefCnt<T>& b) {
    if (a.get() == b.get()) return true;
    if (!a.get() || !b.get()) return false;
    return *a == *b;
  }
  friend bool operator!=(const RefCnt<T>& a, const RefCnt<T>& b) {
    return !(a == b);
  }
  friend bool operator==(const RefCnt<T>& a, const T& b) {
    if (!a.get()) return false;
    return *a == b;
  }
  friend bool operator!=(const RefCnt<T>& a, const T& b) {
    return !(a == b);
  }
  friend bool operator==(const T& a, const RefCnt<T>& b) {
    return b == a;
  }
  friend bool operator!=(const T& a, const RefCnt<T>& b) {
    return !(b == a);
  }

  // Factory function
  template <typename... Args>
  static RefCnt<T> Make(Args&&... args) {
    ControlBlock* mem = (ControlBlock*)malloc(sizeof(ControlBlock));
    if (!mem) return RefCnt<T>();
    try {
      new (mem) ControlBlock(std::forward<Args>(args)...);
    } catch (...) {
      free(mem); // nothing was constructed, so there's nothing to destroy
      throw;
    }
    RefCnt<T> rc;
    rc.cb = mem;
    return rc;
  }
};

// Follows a RefCnt's object without keeping it alive: Lock() gives a RefCnt to it
// while any is left, an empty one after.
template <typename T>
struct WeakRef {
  RefCntCounts* cb = nullptr;

  WeakRef() = default;
  WeakRef(const RefCnt<T>& strong) : cb(strong.cb) {
    if (cb) {
      cb->weak.fetch_add(1, std::memory_order_relaxed);
    }
  }

  WeakRef(const WeakRef& other) : cb(other.cb) {
    if (cb) {
      cb->weak.fetch_add(1, std::memory_order_relaxed);
    }
  }

  // Like RefCnt's: the new block first, then the old one let go.
  WeakRef& operator=(const WeakRef& other) {
    if (this != &other) {
      RefCntCounts* incoming = other.cb;
      if (incoming) {
        incoming->weak.fetch_add(1, std::memory_order_relaxed);
      }
      RefCntCounts* old = cb;
      cb = incoming;
      if (old) old->ReleaseWeak();
    }
    return *this;
  }

  WeakRef(WeakRef&& other) noexcept : cb(other.cb) {
    other.cb = nullptr;
  }

  WeakRef& operator=(WeakRef&& other) noexcept {
    if (this != &other) {
      RefCntCounts* old = cb;
      cb = other.cb;
      other.cb = nullptr;
      if (old) old->ReleaseWeak();
    }
    return *this;
  }

  ~WeakRef() {
    Release();
  }

  void Release() {
    RefCntCounts* old = cb;
    cb = nullptr;
    if (old) old->ReleaseWeak();
  }

  // A strong reference, unless the last one is already gone (then it stays gone:
  // a count that reached zero is never raised again).
  RefCnt<T> Lock() const {
    RefCnt<T> result;
    if (!cb) return result;
    int count = cb->count.load(std::memory_order_relaxed);
    while (count > 0) {
      if (cb->count.compare_exchange_weak(count, count + 1, std::memory_order_acq_rel, std::memory_order_relaxed)) {
        result.cb = static_cast<typename RefCnt<T>::ControlBlock*>(cb);
        break;
      }
    }
    return result;
  }

  bool Expired() const {
    return !cb || cb->count.load(std::memory_order_acquire) == 0;
  }
};
