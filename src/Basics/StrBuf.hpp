#pragma once

#include "Basics/Types.hpp"
#include <string_view>
#include <cstdarg>
#include <vector>

struct StrBuf
{
  struct Chunk {
    U8 *data;
    UZ capacity;
  };

  U8 *data = nullptr;
  UZ size = 0;
  UZ capacity = 0;
  
  std::vector<Chunk> chunks;
  UZ current_chunk_idx = 0;

  StrBuf() = default;

  ~StrBuf() { Destroy(); }

  StrBuf(StrBuf&& other) noexcept : 
    data(other.data), size(other.size), capacity(other.capacity), 
    chunks(std::move(other.chunks)), current_chunk_idx(other.current_chunk_idx) {
    other.data = nullptr;
    other.size = 0;
    other.capacity = 0;
    other.current_chunk_idx = 0;
  }

  StrBuf& operator=(StrBuf&& other) noexcept {
    if (this != &other) {
      Destroy();
      data = other.data;
      size = other.size;
      capacity = other.capacity;
      chunks = std::move(other.chunks);
      current_chunk_idx = other.current_chunk_idx;
      other.data = nullptr;
      other.size = 0;
      other.capacity = 0;
      other.current_chunk_idx = 0;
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
