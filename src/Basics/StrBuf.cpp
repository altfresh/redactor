#include "Basics/StrBuf.hpp"
#include <assert.h>
#include <cstdlib>
#include <cstdio>
#include <cstdarg>
#include <cstring>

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
}

std::string_view StrBuf::AddStr(std::string_view str)
{
  UZ str_size = str.size() + 1;
  UZ at = size;
  if (size + str_size >= capacity) {
    assert(false && "Unhandled: string buffer overflow");
  }
  size += str_size;

  memcpy(data + at, str.data(), str_size-1);
  data[at+str_size] = 0;
  return {(char*)(data + at), str_size-1};
}

std::string_view StrBuf::AddFormatV(ConstCStr fmt, va_list args)
{
  UZ str_length = vsnprintf(NULL, 0, fmt, args);
  if (size + str_length >= capacity) {
    assert(false && "Unhandled: string buffer overflow");
  }

  va_list args_copy;
  va_copy(args_copy, args);
  vsnprintf((char*)data + size, str_length+1, fmt, args_copy);
  va_end(args_copy);
  size += str_length;
  return {(char*)data + size - str_length, str_length};
}

std::string_view StrBuf::AddFormat(ConstCStr fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  std::string_view result = AddFormatV(fmt, args);
  va_end(args);
  return result;
}
