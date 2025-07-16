#pragma once
#include "Types.hpp"

namespace Mem
{

constexpr
UZ AlignUp(UZ size, UZ alignment)
{
  return (size + alignment - 1) & ~(alignment - 1);
}

template <typename T>
T *Zero(T *ptr)
{
  return (T*)memset(ptr, 0, sizeof(T));
}

}