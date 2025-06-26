#ifndef TYPES_HPP
#define TYPES_HPP

#include <stdint.h>
#include <SDL3/SDL.h>
#include <string>
#ifndef CLANGD_IGNORE_PLEASE
#include <new>
#endif
#include <assert.h>
#include "Types.hpp"
#include <string.h>
#include <stdlib.h>

#define internal_function static inline

typedef SDL_FPoint Vector2d;
typedef SDL_FRect Rect;
typedef uint32_t Rgba;

template <class T>
struct Option
{
  bool ok;
  T value;

  static inline constexpr Option<T> No()
  {
    return { false };
  }

  static inline constexpr Option<T> Ok(T value)
  {
    return { true, value };
  }
};

struct Str
{
  U8 *data;
  UZ size;

  inline auto Equals(Str other) -> bool
  {
    if (size != other.size) {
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

  inline auto ToStdString() -> std::string
  {
    return std::string((char*)data, size);
  }

  // allocates a CStr with malloc, i don't recommend using this
  inline auto CopyToCStr() -> CStr
  {
    CStr s = (CStr)malloc(size+1);
    memcpy(s, data, size);
    s[size] = 0;
    return s;
  }

  inline auto CopyToString() -> std::string
  {
    return std::string((char*)data, size);
  }

  static inline auto FromStdString(const std::string &value) -> Str 
  {
    return {(U8*)value.c_str(), value.size()};
  }

  static inline auto FromCStr(ConstCStr cstr) -> Str
  {
    return {(U8*)cstr, strlen(cstr)};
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
  if (value < min) {
    return min;
  } else if (value > max) {
    return max;
  }
  return value;
}

static inline constexpr bool InArrayBounds(UZ value, UZ length)
{
  return value < length;
}

};

constexpr
Rect Inflate(Rect r, F32 by) 
{
  return {r.x-by, r.y-by, r.w+by*2, r.h+by*2};
}

#endif
