#pragma once

#include <string_view>
#include "Types.hpp"

struct StrBuilder
{
  U8* data;
  UZ size;
  UZ capacity;

  StrBuilder() = default;

  ~StrBuilder() { Destroy(); }

  StrBuilder(StrBuilder&& other) noexcept : data(other.data), size(other.size), capacity(other.capacity) {

    other.data = nullptr;

    other.size = 0;

    other.capacity = 0;

  }

  StrBuilder& operator=(StrBuilder&& other) noexcept {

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

  StrBuilder(const StrBuilder&) = delete;

  StrBuilder& operator=(const StrBuilder&) = delete;

  static StrBuilder Create();
  void Destroy();

  void Reserve(UZ new_capacity);
  void Append(std::string_view str);
  void Append(U8 ch);
  std::string_view ToStr();
};