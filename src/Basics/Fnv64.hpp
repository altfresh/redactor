#ifndef REDACTOR_FNV64_HPP
#define REDACTOR_FNV64_HPP

#include "Defines.hpp"

namespace Fnv64
{

constexpr U64 PRIME = 0x100000001B3ULL;

constexpr U64 HashInit()
{
  return 0xCBF29CE484222325ULL;
}

constexpr U64 HashU8(U64 hash, U8 value)
{
  return (hash * PRIME) ^ value;
}

constexpr U64 HashU64(U64 hash, U64 value)
{
  for (UZ i = 0; i < 8; i++)
    hash = HashU8(hash, (value >> (i * 8)) & 0xFF);
  return hash;
}

template <class T>
U64 Hash(U64 hash, T data)
{
  U8 *t = reinterpret_cast<U8*>(&data);
  for (UZ i=0; i<sizeof(T); i++) {
    hash = HashU8(hash, t[i]);
  }
  return hash;
}

constexpr U64 HashStr(U64 hash, Str str)
{
  for (UZ i = 0; i < str.size; i++)
    hash = HashU8(hash, str.data[i]);
  return hash;
}

}

#endif
