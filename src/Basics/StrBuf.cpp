#include "Basics/StrBuf.hpp"
#include <assert.h>
#include <cstdlib>
#include <cstdio>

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

Str StrBuf::AddCstr(ConstCStr str)
{
  UZ str_size = strlen(str) + 1;
  UZ at = size;
  if (size + str_size >= capacity) {
    assert(false && "Unhandled: string buffer overflow");
  }
  size += str_size;

  memcpy(data + at, str, str_size);
  return {data + at, str_size - 1};
}

Str StrBuf::AddStr(Str str)
{
  UZ str_size = str.size;
  UZ at = size;
  if (size + str_size >= capacity)
  {
    assert(false && "Unhandled: string buffer overflow");
  }
  size += str_size + 1;

  memcpy(data + at, str.data, str_size);
  data[at + str_size] = '\0';
  return {data + at, str_size};
}

Str StrBuf::AddFormatV(ConstCStr fmt, va_list args)
{
  UZ str_length = vsnprintf(NULL, 0, fmt, args);
  if (size + str_length >= capacity)
  {
    assert(false && "Unhandled: string buffer overflow");
  }

  va_list args_copy;
  va_copy(args_copy, args);
  vsnprintf((char*)data + size, str_length+1, fmt, args_copy);
  va_end(args_copy);
  size += str_length;
  return {data + size - str_length, str_length};
}

Str StrBuf::AddFormat(ConstCStr fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  Str Result = AddFormatV(fmt, args);
  va_end(args);
  return Result;
}
