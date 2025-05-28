#ifndef TYPES_HPP
#define TYPES_HPP

#include <stdint.h>
#include <SDL3/SDL.h>
#ifndef CLANGD_IGNORE_PLEASE
#include <new>
#endif
#include <assert.h>

typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;

typedef size_t usz;

typedef float f32;
typedef double f64;

typedef char c8;
typedef i32 codepoint;

typedef char *cstr;
typedef const char *const_cstr;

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

    bool Equals(str other)
    {
        if (Size != other.Size)
        {
            return false;
        }
        return memcmp(Data, other.Data, Size) == 0;
    }

    const_cstr ToCStr()
    {
        return (const_cstr)Data;
    }

    str SubStr(usz start, usz end)
    {
        assert(start <= end && end <= Size);
        return {(u8*)Data + start, end - start};
    }

    static inline str FromCStr(const_cstr cstr)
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

