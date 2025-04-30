#ifndef TYPES_HPP
#define TYPES_HPP

#include <stdint.h>
#include <SDL3/SDL.h>
#ifndef CLANGD_IGNORE_PLEASE
#include <new>
#endif

typedef int8_t I8;
typedef int16_t I16;
typedef int32_t I32;
typedef int64_t I64;

typedef uint8_t U8;
typedef uint16_t U16;
typedef uint32_t U32;
typedef uint64_t U64;

typedef size_t USZ;

typedef float F32;
typedef double F64;

typedef bool Bool;
typedef char C8;

typedef char *Cstr;
typedef const char *ConstCstr;

typedef SDL_Point Point2D;
typedef SDL_Rect Rect;

struct Str
{
    U8 *data;
    USZ size;

    static inline Str from_cstr(ConstCstr cstr)
    {
        return {(U8*)cstr, strlen(cstr)};
    }
};

inline Str operator""_str(ConstCstr cstr)
{
    return Str::from_cstr(cstr);
}

static inline size_t align_up(size_t size, size_t alignment)
{
    return (size + alignment - 1) & ~(alignment - 1);
}

// Used by C++ code to construct objects in memory allocated by C code.
template <typename T>
T *placement_new(void *ptr)
{
    return new (ptr) T();
}

#endif

