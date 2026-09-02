#pragma once

#include "Basics/Types.hpp"
#include <string_view>
#include <cstdarg>

struct StrBuf
{
  U8 *data = nullptr;
  UZ size = 0;
  UZ capacity = 0;

  static StrBuf Create(UZ capacity);
  std::string_view AddStr(std::string_view str);
  std::string_view AddFormatV(ConstCStr format, va_list args);
  std::string_view AddFormat(ConstCStr format, ...);
  void Reset();
  void Destroy();
};
