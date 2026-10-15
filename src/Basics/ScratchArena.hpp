#pragma once

#include "Types.hpp"
#include <vector>

struct ScratchArena
{
  struct Chunk {
    U8 *data = nullptr;
    UZ size = 0;
  };

  U8 *data = nullptr;
  UZ size = 0;
  UZ used = 0;
  std::vector<Chunk> chunks;

  ScratchArena(UZ capacity = 65536);
  ~ScratchArena();

  ScratchArena(const ScratchArena&) = delete;
  ScratchArena &operator=(const ScratchArena&) = delete;

  ScratchArena(ScratchArena &&other) noexcept;
  ScratchArena &operator=(ScratchArena &&other) noexcept;

  auto Alloc(UZ size) -> U8*;
  void Reset();

  template <typename T>
  auto Alloc() -> T*
  {
    return (T*)Alloc(sizeof(T));
  }
};

