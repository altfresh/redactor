#include "StrBuilder.hpp"
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#define STR_BUILDER_DEFAULT_CAPACITY 1024

StrBuilder StrBuilder::Create()
{
  StrBuilder result = {};
  result.data = (U8*)malloc(STR_BUILDER_DEFAULT_CAPACITY);
  if (!result.data) throw std::runtime_error("str_builder: malloc failed");
  result.size = 0;
  result.capacity = STR_BUILDER_DEFAULT_CAPACITY;
  return result;
}

void StrBuilder::Destroy()
{
  free(data);
  data = nullptr;
  size = 0;
  capacity = 0;
}

void StrBuilder::Reserve(UZ new_capacity)
{
  if (new_capacity > capacity) {
    U8 *new_data = (U8*)realloc(data, new_capacity);
    if (!new_data) throw std::runtime_error("str_builder: realloc failed");
    data = new_data;
    capacity = new_capacity;
  }
}

void StrBuilder::Append(std::string_view str)
{
  UZ req_capacity = size + str.size() + 1;
  if (req_capacity > capacity) {
    UZ new_capacity = req_capacity * 3 / 2;
    Reserve(new_capacity);
  }

  memcpy(data + size, str.data(), str.size());
  size += str.size();
  data[size] = '\0';
}

void StrBuilder::Append(U8 Ch)
{
  UZ req_capacity = size + 1 + 1;
  if (req_capacity > capacity) {
    UZ new_capacity = req_capacity * 3 / 2;
    Reserve(new_capacity);
  }

  data[size] = Ch;
  size++;
  data[size] = '\0';
}

std::string_view StrBuilder::ToStr()
{
  if (data != nullptr) {
    return {(char*)data, size};
  } else {
    return {"", size};
  }
}
