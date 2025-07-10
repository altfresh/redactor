#pragma once

#include <string_view>
#include <cassert>

struct TempStringBuf
{
  char data[512];

  inline
  TempStringBuf()
  {
    data[0]=0;
  }

  inline
  TempStringBuf(std::string_view data)
  {
    if (data.size() > sizeof(this->data)-1) {
      assert(false && "key size too big");
    }
    memcpy(this->data, data.data(), data.size());
    this->data[data.size()] = 0;
  }

  inline
  char *c_str()
  {
    return data;
  }
};
