#pragma once

#include <cstdarg>
#include <string_view>
#include <cassert>
#include <stdexcept>
#include <cstring>
#include <algorithm>

struct TempStringBuf
{
  char data[512];
  size_t len = 0;

  inline
  TempStringBuf()
  {
    data[0] = 0;
    len = 0;
  }

  inline
  TempStringBuf(std::string_view text)
  {
    if (text.size() > sizeof(data) - 1) {
      throw std::runtime_error("Too much data in TempStringBuf");
    }
    memcpy(data, text.data(), text.size());
    data[text.size()] = 0;
    len = text.size();
  }

  [[gnu::format(printf, 1, 2)]]
  static inline
  auto Fmt(const char *fmt, ...) -> TempStringBuf
  {
    TempStringBuf buf;
    va_list va;
    va_start(va, fmt);
    int n = vsnprintf(buf.data, sizeof(buf.data), fmt, va);
    va_end(va);
    buf.len = (n > 0) ? (size_t)std::min<int>(n, sizeof(buf.data) - 1) : 0;
    return buf;
  }

  inline char *c_str() { return data; }
  inline const char *c_str() const { return data; }

  inline operator std::string_view() const { return std::string_view(data, len); }
  inline std::string_view view() const { return std::string_view(data, len); }

  inline size_t size() const { return len; }
  inline bool empty() const { return len == 0; }

  inline void clear()
  {
    data[0] = 0;
    len = 0;
  }

  inline void append(std::string_view text)
  {
    if (len + text.size() > sizeof(data) - 1) {
      throw std::runtime_error("TempStringBuf buffer overflow on append");
    }
    memcpy(data + len, text.data(), text.size());
    len += text.size();
    data[len] = 0;
  }

  inline TempStringBuf &operator+=(std::string_view text)
  {
    append(text);
    return *this;
  }

  inline bool operator==(std::string_view other) const
  {
    return view() == other;
  }

  inline bool operator!=(std::string_view other) const
  {
    return view() != other;
  }
};
