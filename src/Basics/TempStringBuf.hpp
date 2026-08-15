#pragma once

#include <cstdarg>
#include <string_view>
#include <cassert>
#include <stdexcept>
#include <cstring>

struct TempStringBuf
{
  char data[512];

  inline
  TempStringBuf()
  {
    data[0]=0;
  }

  inline
  TempStringBuf(std::string_view data)
  {
    if (data.size() > sizeof(this->data)-1) {
      throw std::runtime_error("Too much data in TempStringBuf");
    }
    memcpy(this->data, data.data(), data.size());
    this->data[data.size()] = 0;
  }

  [[gnu::format(printf, 1, 2)]]
  static inline
  auto Fmt(const char *fmt, ...) -> TempStringBuf
  {
    TempStringBuf buf;
    va_list va;
    va_start(va, fmt);
    vsnprintf(buf.data, 512, fmt, va);
    va_end(va);
    return buf;
  }

  inline
  char *c_str()
  {
    return data;
  }

  operator std::string_view()
  {
    return c_str();
  }
};
