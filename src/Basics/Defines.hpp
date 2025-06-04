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

struct Str
{
    U8 *data;
    UZ size;

    inline auto Equals(Str other) -> bool
    {
        if (size != other.size)
        {
            return false;
        }
        return memcmp(data, other.data, size) == 0;
    }

    // will not work soon
    inline auto ToCStr() -> ConstCStr 
    {
        return (ConstCStr)data;
    }

    inline auto SubStr(UZ start, UZ end) -> Str
    {
        assert(start <= end && end <= size);
        return {(U8*)data + start, end - start};
    }

    // allocates a CStr with malloc, i don't recommend using this
    inline auto CopyToCStr() -> CStr
    {
        CStr S = (CStr)malloc(size+1);
        memcpy(S, data, size);
        S[size] = 0;
        return S;
    }

    static inline auto FromCStr(ConstCStr CStr) -> Str
    {
        return {(U8*)CStr, strlen(CStr)};
    }
};


inline Str operator""_s(const char *Str, size_t len)
{
    return {(U8*)Str, len};
}

namespace Mem 
{
    static UZ AlignUp(UZ size, UZ alignment)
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

    static inline constexpr bool InArrayBounds(UZ Value, UZ Length)
    {
        return Value < Length;
    }
};

#endif

