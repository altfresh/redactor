#ifndef REDACTOR_FNV64_HPP
#define REDACTOR_FNV64_HPP

#include "Defines.hpp"

namespace Fnv64
{
constexpr u64 Prime = 0x100000001B3ULL;

static inline constexpr u64 Init()
{
    return 0xCBF29CE484222325ULL;
}

static inline constexpr u64 U8(u64 Hash, u8 Value)
{
    return (Hash * Prime) ^ Value;
}

static inline constexpr u64 U64(u64 Hash, u64 Value)
{
    for (u8 i = 0; i < 8; i++)
    {
        Hash = U8(Hash, (Value >> (i * 8)) & 0xFF);
    }
    return Hash;
}

static inline constexpr u64 Str(u64 Hash, str Str)
{
    for (usz i = 0; i < Str.Size; i++)
    {
        Hash = U8(Hash, Str.Data[i]);
    }
    return Hash;
}

}

#endif
