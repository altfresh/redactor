#pragma once
#include <utility>
#include <cstdlib>
#include <new>

template <typename T>
struct Box {
  T* ptr;

  Box() : ptr(nullptr) {}
  explicit Box(T* p) : ptr(p) {}

  // Move-only semantics
  Box(Box&& other) noexcept : ptr(other.ptr) {
    other.ptr = nullptr;
  }
  
  Box& operator=(Box&& other) noexcept {
    if (this != &other) {
      if (ptr) {
        ptr->~T();
        free(ptr);
      }
      ptr = other.ptr;
      other.ptr = nullptr;
    }
    return *this;
  }

  // Prevent copying
  Box(const Box&) = delete;
  Box& operator=(const Box&) = delete;

  ~Box() {
    if (ptr) {
      ptr->~T();
      free(ptr);
    }
  }

  T* get() const { return ptr; }
  T* operator->() const { return ptr; }
  T& operator*() const { return *ptr; }

  operator bool() const { return ptr != nullptr; }

  // Factory function
  template <typename... Args>
  static Box<T> Make(Args&&... args) {
    T* mem = (T*)malloc(sizeof(T));
    if (!mem) return Box<T>(); 
    new (mem) T(std::forward<Args>(args)...);
    return Box<T>(mem);
  }
};
