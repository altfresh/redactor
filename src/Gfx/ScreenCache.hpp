#ifndef REDACTOR_SCREEN_CACHE_HPP
#define REDACTOR_SCREEN_CACHE_HPP

#include <functional>
#include "Basics/Defines.hpp"

struct ScreenCache
{
  U64 *hashes_prev;
  U64 *hashes_curr;
  U64 cells_x;
  U64 cells_y;

  static ScreenCache Create(F32 width, F32 height);
  void Resize(F32 width, F32 height);
  void Destroy();

  void AddCommand(U64 hash, rect rect);
  void Swap(Closure<void(U64 hash, rect rect)> CallBack);
};

#endif

