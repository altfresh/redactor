#ifndef STRINGBUF_HPP
#define STRINGBUF_HPP

#include "Basics/Defines.hpp"

struct StrBuf
{
  U8 *data;
  UZ size;
  UZ capacity;

  static StrBuf Create(UZ Capacity);
  Str AddCstr(ConstCStr Str);
  Str AddStr(Str Str);
  Str AddFormat(ConstCStr Format, ...);
  Str AddFormatV(ConstCStr Format, va_list Args);
  void Reset();
  void Destroy();
};

#endif

