#pragma once

#include "Basics/Types.hpp"
#include <string_view>
#include <cstdarg>

struct StrBuf
{
  U8 *data = nullptr;
  UZ size = 0;
  UZ capacity = 0;

  StrBuf() = default;

  ~StrBuf() { Destroy(); }

  StrBuf(StrBuf&& other) noexcept : data(other.data), size(other.size), capacity(other.capacity) {

    other.data = nullptr;

    other.size = 0;

    other.capacity = 0;

  }

  StrBuf& operator=(StrBuf&& other) noexcept {

    if (this != &other) {

      Destroy();

      data = other.data;

      size = other.size;

      capacity = other.capacity;

      other.data = nullptr;

      other.size = 0;

      other.capacity = 0;

    }

    return *this;

  }

  StrBuf(const StrBuf&) = delete;

  StrBuf& operator=(const StrBuf&) = delete;

  static StrBuf Create(UZ capacity);
  std::string_view AddStr(std::string_view str);
  std::string_view AddFormatV(ConstCStr format, va_list args);
  std::string_view AddFormat(ConstCStr format, ...);
  void Reset();
  void Destroy();
};
