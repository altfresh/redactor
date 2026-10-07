#pragma once

#include "Types.hpp"

struct ScratchArena
{
  U8 *data;
  UZ size;
  UZ used;

  ScratchArena(UZ capacity);
  ~ScratchArena();

  ScratchArena(const ScratchArena&) = delete;
  ScratchArena &operator=(const ScratchArena&) = delete;

  auto Alloc(UZ size) -> U8*;

  template <typename T>
  auto Alloc() -> T*
  {
    return (T*)Alloc(sizeof(T));
  }
};

