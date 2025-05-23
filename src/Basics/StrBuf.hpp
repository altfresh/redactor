#ifndef STRINGBUF_HPP
#define STRINGBUF_HPP

#include "Basics/Defines.hpp"

struct strbuf
{
    u8 *Data;
    usz Size;
    usz Capacity;

    static strbuf Create(usz Capacity);
    str AddCstr(const_cstr Str);
    str AddStr(str Str);
    str AddFormat(const_cstr Format, ...);
    str AddFormatV(const_cstr Format, va_list Args);
    void Reset();
    void Destroy();
};

#endif

