#ifndef REDACTOR_ARENA_HPP
#define REDACTOR_ARENA_HPP

#include "Basics/Defines.hpp"

struct ScratchArena
{
  U8 *data;
  UZ size;
  UZ used;

  static auto New(UZ size) -> ScratchArena*;
  auto Del() -> void;

  auto Alloc(UZ size) -> U8*;

  template <typename T>
  auto Alloc() -> T*
  {
    return (T*)Alloc(sizeof(T));
  }

  auto AllocCstr(Str str) -> char*
  {
    U8 *buf = Alloc(str.size + 1);
    memcpy(buf, str.data, str.size);
    buf[str.size] = '\0';
    return (char*)buf;
  }
};

#endif
