#ifndef REDACTOR_FNV64_HPP
#define REDACTOR_FNV64_HPP

#include "Defines.hpp"

namespace Fnv64
{
constexpr U64 Prime = 0x100000001B3ULL;

static inline constexpr U64 HashInit()
{
    return 0xCBF29CE484222325ULL;
}

static inline constexpr U64 HashU8(U64 Hash, U8 Value)
{
    return (Hash * Prime) ^ Value;
}

static inline constexpr U64 HashU64(U64 Hash, U64 Value)
{
    for (U8 i = 0; i < 8; i++)
    {
        Hash = HashU8(Hash, (Value >> (i * 8)) & 0xFF);
    }
    return Hash;
}

static inline constexpr U64 HashStr(U64 Hash, Str Str)
{
    for (UZ i = 0; i < Str.size; i++)
    {
        Hash = HashU8(Hash, Str.data[i]);
    }
    return Hash;
}
}

#endif
