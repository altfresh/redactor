#pragma once

#include "Defines.hpp"

struct StrBuilder
{
  U8* data;
  UZ size;
  UZ capacity;

  static StrBuilder Create();
  void Destroy();

  void Reserve(UZ new_capacity);
  void Append(Str str);
  void Append(U8 ch);
  Str ToStr();
};