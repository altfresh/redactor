#pragma once

#include <string_view>
#include "Types.hpp"

struct StrBuilder
{
  U8* data;
  UZ size;
  UZ capacity;

  static StrBuilder Create();
  void Destroy();

  void Reserve(UZ new_capacity);
  void Append(std::string_view str);
  void Append(U8 ch);
  std::string_view ToStr();
};