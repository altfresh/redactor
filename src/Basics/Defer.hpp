#pragma once

template <class T>
struct Defer
{
  T action;

  Defer(T _action) : action(_action) {
  }

  ~Defer() {
    action();
  }
};