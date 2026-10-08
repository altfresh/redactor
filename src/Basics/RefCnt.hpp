#pragma once
#include <utility>
#include <cstdlib>
#include <atomic>
#include <new>

template <typename T>
struct RefCnt {
  struct ControlBlock {
    std::atomic<int> count;
    T value;

    template <typename... Args>
    ControlBlock(Args&&... args) : count(1), value(std::forward<Args>(args)...) {}
  };

  ControlBlock* cb;

  RefCnt() : cb(nullptr) {}

  // Copy semantics
  RefCnt(const RefCnt& other) : cb(other.cb) {
    if (cb) {
      cb->count.fetch_add(1, std::memory_order_relaxed);
    }
  }
  
  RefCnt& operator=(const RefCnt& other) {
    if (this != &other) {
      Release();
      cb = other.cb;
      if (cb) {
        cb->count.fetch_add(1, std::memory_order_relaxed);
      }
    }
    return *this;
  }

  // Move semantics
  RefCnt(RefCnt&& other) noexcept : cb(other.cb) {
    other.cb = nullptr;
  }
  
  RefCnt& operator=(RefCnt&& other) noexcept {
    if (this != &other) {
      Release();
      cb = other.cb;
      other.cb = nullptr;
    }
    return *this;
  }

  ~RefCnt() {
    Release();
  }

  void Release() {
    if (cb) {
      if (cb->count.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        cb->value.~T();
        free(cb);
      }
      cb = nullptr;
    }
  }

  T* get() const { return cb ? &cb->value : nullptr; }
  T* operator->() const { return get(); }
  T& operator*() const { return *get(); }

  operator bool() const { return cb != nullptr; }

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
