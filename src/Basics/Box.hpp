#pragma once
#include <utility>
#include <cstdlib>
#include <new>
#include <type_traits>

template <typename T>
struct Box {
  T* ptr;

  Box() : ptr(nullptr) {}
  explicit Box(T* p) : ptr(p) {}

  // Move-only semantics
  Box(Box&& other) noexcept : ptr(other.ptr) {
    other.ptr = nullptr;
  }

  // A Box of a derived type moves into a Box of its base, as long as the base's
  // destructor is virtual (otherwise destroying it would skip the derived part).
  template <typename U>
    requires (!std::is_same_v<U, T> && std::is_convertible_v<U*, T*> && std::has_virtual_destructor_v<T>)
  Box(Box<U>&& other) noexcept : ptr(other.ptr) {
    other.ptr = nullptr;
  }

  // Takes `other`'s object before destroying the old one, which may own
  // `other` (node = std::move(node->next)).
  Box& operator=(Box&& other) noexcept {
    if (this != &other) {
      T* old = ptr;
      ptr = other.ptr;
      other.ptr = nullptr;
      Destroy(old);
    }
    return *this;
  }

  // Prevent copying
  Box(const Box&) = delete;
  Box& operator=(const Box&) = delete;

  ~Box() {
    Destroy(ptr);
  }

  T* get() const { return ptr; }
  T* operator->() const { return ptr; }
  T& operator*() const { return *ptr; }

  operator bool() const { return ptr != nullptr; }

  // Gives up ownership without destroying the object, e.g. to pass it through a
  // void * (a thread's userdata); whoever gets it puts it back in a Box(T *).
  T* Release() {
    T* p = ptr;
    ptr = nullptr;
    return p;
  }

  // Factory function
  template <typename... Args>
  static Box<T> Make(Args&&... args) {
    T* mem = (T*)malloc(sizeof(T));
    if (!mem) return Box<T>(); 
    try {
      new (mem) T(std::forward<Args>(args)...);
    } catch (...) {
      free(mem); // nothing was constructed, so there's nothing to destroy
      throw;
    }
    return Box<T>(mem);
  }

private:
  // Make allocated the whole object, which, once upcast, `p` may point into the
  // middle of (a base that isn't the first one); dynamic_cast<void *> finds its start.
  static void Destroy(T* p) {
    if (!p) return;
    void* mem = p;
    if constexpr (std::is_polymorphic_v<T>) mem = dynamic_cast<void*>(p);
    p->~T();
    free(mem);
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
      T* old = ptr;
      ptr = other.ptr;
      other.ptr = nullptr;
      free(old);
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
