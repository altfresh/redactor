#include "Basics/StrBuf.hpp"
#include <assert.h>
#include <cstdlib>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <stdexcept>
#include <algorithm>

StrBuf StrBuf::Create(UZ capacity)
{
  StrBuf buf = {};
  buf.data = (U8 *)malloc(capacity);
  buf.capacity = capacity;
  buf.size = 0;
  if (buf.data) {
    buf.chunks.push_back({buf.data, capacity});
  }
  buf.current_chunk_idx = 0;
  return buf;
}

void StrBuf::Reset()
{
  if (!chunks.empty()) {
    current_chunk_idx = 0;
    data = chunks[0].data;
    capacity = chunks[0].capacity;
  }
  size = 0;
}

void StrBuf::Destroy()
{
  for (auto &chunk : chunks) {
    free(chunk.data);
  }
  chunks.clear();
  data = nullptr;
  size = 0;
  capacity = 0;
  current_chunk_idx = 0;
}

static void StrBufEnsure(StrBuf *buf, UZ str_size)
{
  if (buf->size + str_size > buf->capacity) {
    if (buf->current_chunk_idx + 1 < buf->chunks.size()) {
      buf->current_chunk_idx++;
      buf->data = buf->chunks[buf->current_chunk_idx].data;
      buf->capacity = buf->chunks[buf->current_chunk_idx].capacity;
      buf->size = 0;
      if (buf->capacity >= str_size) {
        return;
      }
    }
    
    UZ new_cap = std::max(buf->capacity * 2, str_size);
    U8 *new_data = (U8*)malloc(new_cap);
    
    if (buf->current_chunk_idx + 1 < buf->chunks.size()) {
      // If we skipped a chunk because it was too small, insert the new one after current
      buf->current_chunk_idx++;
      buf->chunks.insert(buf->chunks.begin() + buf->current_chunk_idx, {new_data, new_cap});
    } else {
      buf->chunks.push_back({new_data, new_cap});
      buf->current_chunk_idx = buf->chunks.size() - 1;
    }
    
    buf->data = new_data;
    buf->capacity = new_cap;
    buf->size = 0;
  }
}

std::string_view StrBuf::AddStr(std::string_view str)
{
  UZ str_size = str.size() + 1;
  StrBufEnsure(this, str_size);
  UZ at = this->size;
  this->size += str_size;

  memcpy(this->data + at, str.data(), str.size());
  this->data[at + str.size()] = 0;
  return {(char*)(this->data + at), str.size()};
}

std::string_view StrBuf::AddFormatV(ConstCStr fmt, va_list args)
{
  va_list args_copy1;
  va_copy(args_copy1, args);
  UZ str_length = vsnprintf(NULL, 0, fmt, args_copy1);
  va_end(args_copy1);

  UZ str_size = str_length + 1;
  StrBufEnsure(this, str_size);

  va_list args_copy2;
  va_copy(args_copy2, args);
  vsnprintf((char*)this->data + this->size, str_size, fmt, args_copy2);
  va_end(args_copy2);

  UZ at = this->size;
  this->size += str_size;
  return {(char*)this->data + at, str_length};
}

std::string_view StrBuf::AddFormat(ConstCStr fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  std::string_view result = AddFormatV(fmt, args);
  va_end(args);
  return result;
}
