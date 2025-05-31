#ifndef TYPES_HPP
#define TYPES_HPP

#include <stdint.h>
#include <SDL3/SDL.h>
#ifndef CLANGD_IGNORE_PLEASE
#include <new>
#endif
#include <assert.h>
#include "PortableTypes.hpp"
#include <string.h>
#include <stdlib.h>

typedef SDL_FPoint vector2d;
typedef SDL_FRect rect;
typedef uint32_t rgba;

template <class t>
struct option
{
    bool Ok;
    t Value;

    static inline constexpr option<t> no()
    {
        return { false };
    }

    static inline constexpr option<t> ok(t Value)
    {
        return { true, Value };
    }
};

struct str
{
    u8 *Data;
    usz Size;

    inline auto Equals(str other) -> bool
    {
        if (Size != other.Size)
        {
            return false;
        }
        return memcmp(Data, other.Data, Size) == 0;
    }

    // will not work soon
    inline auto ToCStr() -> const_cstr 
    {
        return (const_cstr)Data;
    }

    inline auto SubStr(usz start, usz end) -> str
    {
        assert(start <= end && end <= Size);
        return {(u8*)Data + start, end - start};
    }

    // allocates a cstr with malloc, i don't recommend using this
    inline auto CopyToCStr() -> cstr
    {
        cstr S = (cstr)malloc(Size+1);
        memcpy(S, Data, Size);
        S[Size] = 0;
        return S;
    }

    static inline auto FromCStr(const_cstr cstr) -> str
    {
        return {(u8*)cstr, strlen(cstr)};
    }
};


inline str operator""_s(const char *str, size_t len)
{
    return {(u8*)str, len};
}

namespace Mem 
{
    static usz AlignUp(usz size, usz alignment)
    {
        return (size + alignment - 1) & ~(alignment - 1);
    }

    template <typename T>
    T *PlacementNew(void *ptr)
    {
        return new (ptr) T();
    }

    template <typename T>
    T *Zero(T *ptr)
    {
        return (T*)memset(ptr, 0, sizeof(T));
    }
}

namespace Math 
{
    template <typename T>
    T Min(T value, T min)
    {
        return value < min ? value : min;
    }

    template <typename T>
    T Max(T value, T max)
    {
        return value > max ? value : max;
    }

    template <typename T>
    T Clamp(T value, T min, T max)
    {
        if (value < min)
        {
            return min;
        }
        else if (value > max)
        {
            return max;
        }
        return value;
    }

    static inline constexpr bool InArrayBounds(usz Value, usz Length)
    {
        return Value < Length;
    }
};

#endif

