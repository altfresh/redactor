#ifndef REDACTOR_FNV64_HPP
#define REDACTOR_FNV64_HPP

#include "Defines.hpp"

namespace Fnv64
{

constexpr U64 PRIME = 0x100000001B3ULL;

static inline constexpr U64 HashInit()
{
  return 0xCBF29CE484222325ULL;
}

static inline constexpr U64 HashU8(U64 hash, U8 value)
{
  return (hash * PRIME) ^ value;
}

static inline constexpr U64 HashU64(U64 hash, U64 value)
{
  for (U8 i = 0; i < 8; i++)
    hash = HashU8(hash, (value >> (i * 8)) & 0xFF);
  return hash;
}

static inline constexpr U64 HashStr(U64 hash, Str str)
{
  for (UZ i = 0; i < str.size; i++)
    hash = HashU8(hash, str.data[i]);
  return hash;
}

}

#endif
