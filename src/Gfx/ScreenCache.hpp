#pragma once

#include <functional>
#include "Basics/Types.hpp"
#include "Basics/Math.hpp"

struct ScreenCache
{
  U64 *hashes_prev;
  U64 *hashes_curr;
  I64 cells_x;
  I64 cells_y;

  static ScreenCache Create(F32 width, F32 height);
  void Resize(F32 width, F32 height);
  void Destroy();

  void AddCommand(U64 hash, Rect rect);
  void Swap(std::function<void(U64 hash, Rect rect)> callback);
};
