#include "Basics/StrBuf.hpp"
#include <assert.h>
#include <cstdlib>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <stdexcept>

StrBuf StrBuf::Create(UZ capacity)
{
  StrBuf buf = {};
  buf.data = (U8 *)malloc(capacity);
  buf.capacity = capacity;
  buf.size = 0;
  return buf;
}

void StrBuf::Reset()
{
  size = 0;
}

void StrBuf::Destroy()
{
  free(data);
  data = nullptr;
}

std::string_view StrBuf::AddStr(std::string_view str)
{
  UZ str_size = str.size() + 1;
  UZ at = size;
  if (size + str_size > capacity) {
    throw std::runtime_error("Unhandled: string buffer overflow in AddStr");
  }
  size += str_size;

  memcpy(data + at, str.data(), str.size());
  data[at + str.size()] = 0;
  return {(char*)(data + at), str.size()};
}

std::string_view StrBuf::AddFormatV(ConstCStr fmt, va_list args)
{
  va_list args_copy1;
  va_copy(args_copy1, args);
  UZ str_length = vsnprintf(NULL, 0, fmt, args_copy1);
  va_end(args_copy1);

  UZ str_size = str_length + 1;
  if (size + str_size > capacity) {
    throw std::runtime_error("Unhandled: string buffer overflow in AddFormatV");
  }

  va_list args_copy2;
  va_copy(args_copy2, args);
  vsnprintf((char*)data + size, str_size, fmt, args_copy2);
  va_end(args_copy2);

  UZ at = size;
  size += str_size;
  return {(char*)data + at, str_length};
}

std::string_view StrBuf::AddFormat(ConstCStr fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  std::string_view result = AddFormatV(fmt, args);
  va_end(args);
  return result;
}
