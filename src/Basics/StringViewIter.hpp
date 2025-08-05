#pragma once

#include "Basics/Types.hpp"
#include <string_view>

struct StringViewIter
{
  std::string_view str;
  UZ index;

  StringViewIter(std::string_view str)
    : str(str)
    , index(0)
  {}

  auto Get() const -> char
  {
    if (IsEnd()) {
      return '\0';
    }
    return str[index];
  }

  auto Next() -> void
  {
    if (IsEnd()) {
      return;
    }
    index++;
  }

  auto Pos() const -> UZ
  {
    return index;
  }

  auto IsEnd() const -> bool
  {
    return index >= str.size();
  }
};
