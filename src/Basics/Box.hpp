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

template <typename T>
struct ArrayBox {
  T* ptr;

  ArrayBox() : ptr(nullptr) {}
  explicit ArrayBox(T* p) : ptr(p) {}

  ArrayBox(ArrayBox&& other) noexcept : ptr(other.ptr) {
    other.ptr = nullptr;
  }
  
  ArrayBox& operator=(ArrayBox&& other) noexcept {
    if (this != &other) {
      if (ptr) {
        free(ptr);
      }
      ptr = other.ptr;
      other.ptr = nullptr;
    }
    return *this;
  }

  ArrayBox(const ArrayBox&) = delete;
  ArrayBox& operator=(const ArrayBox&) = delete;

  ~ArrayBox() {
    if (ptr) {
      free(ptr);
    }
  }

  T* get() const { return ptr; }
  T& operator[](size_t index) const { return ptr[index]; }

  operator bool() const { return ptr != nullptr; }

  static ArrayBox<T> Make(size_t count) {
    T* mem = (T*)calloc(count, sizeof(T));
    return ArrayBox<T>(mem);
  }
};
