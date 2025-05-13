#ifndef STRINGBUF_HPP
#define STRINGBUF_HPP

#include "Basics/Defines.hpp"

struct stringbuf
{
    u8 *Data;
    usz Size;
    usz Capacity;

    static stringbuf Make(usz Capacity);
    str AddCstr(const_cstr Str);
    str AddStr(str Str);
    str AddFormat(const_cstr Format, ...);
    str AddFormatV(const_cstr Format, va_list Args);
    void Reset();
    void Free();
};

#endif

