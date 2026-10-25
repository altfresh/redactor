#pragma once

#include <utility>

// Owns a handle a C API gives out, and frees it with that API's free function:
//
//   Owned<SDL_Texture *, SDL_DestroyTexture> texture(SDL_CreateTexture(...));
//   Owned<int, close, -1> fd(open(path, O_RDONLY));
//   Owned<FILE *, [](FILE *f) { fclose(f); }> file(fopen(path, "rb"));
//
// `Null` is the value that holds nothing (nullptr for pointers, -1 for file
// descriptors): it is never freed, and a moved-from Owned holds it. For a value
// that needs more than the handle itself to be freed (a JSValue needs its
// JSContext), write a type that stores that context instead (see JsValue.hpp).
template <typename T, auto Free, T Null = T{}>
struct Owned
{
  T value = Null;

  Owned() = default;
  explicit Owned(T v) : value(v) {}
  ~Owned() { this->Reset(); }

  Owned(const Owned &) = delete;
  Owned &operator=(const Owned &) = delete;

  Owned(Owned &&other) noexcept : value(std::exchange(other.value, Null)) {}
  Owned &operator=(Owned &&other) noexcept {
    if (this != &other) this->Reset(std::exchange(other.value, Null));
    return *this;
  }

  T get() const { return value; }
  operator T() const { return value; }
  explicit operator bool() const { return value != Null; }

  // Frees what it holds (if anything) and takes `v` instead.
  void Reset(T v = Null) {
    T old = std::exchange(value, v);
    if (old != Null) Free(old);
  }

  // Gives up the handle without freeing it, for an API that takes ownership.
  T Release() { return std::exchange(value, Null); }

  // For an API that hands the handle out through a pointer, e.g.
  // sqlite3_open(path, db.Out()). Frees what it held first.
  T *Out() {
    this->Reset();
    return &value;
  }
};
