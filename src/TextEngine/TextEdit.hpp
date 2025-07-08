#pragma once
#include "Buffer.hpp"

struct TextEdit
{
  enum class Kind {
    INSERT,
    REMOVE
  };

  Kind kind;
  BufferRange range;
  std::string_view value;
};

