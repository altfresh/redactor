#ifndef REDACTOR_ARENA_HPP
#define REDACTOR_ARENA_HPP

#include "Basics/Defines.hpp"

struct ScratchArena
{
  U8 *data;
  UZ size;
  UZ used;

  ScratchArena(UZ size);
  ~ScratchArena();

  ScratchArena(const ScratchArena&) = delete;
  ScratchArena &operator=(const ScratchArena&) = delete;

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
