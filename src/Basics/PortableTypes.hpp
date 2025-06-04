#ifndef REDACTOR_BASICS_PORTABLE_TYPES_HPP
#define REDACTOR_BASICS_PORTABLE_TYPES_HPP

#include <cstdint>
#include <functional>

typedef int8_t I8;
typedef int16_t I16;
typedef int32_t I32;
typedef int64_t I64;

typedef uint8_t U8;
typedef uint16_t U16;
typedef uint32_t U32;
typedef uint64_t U64;

typedef size_t UZ;

typedef float F32;
typedef double F64;

typedef I32 Rune;

typedef char *CStr;
typedef const char *ConstCStr;

template <typename T>
using Closure = std::function<T>;

#endif // REDACTOR_BASICS_PORTABLE_TYPES_HPP

