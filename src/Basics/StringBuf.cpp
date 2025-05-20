#include "Basics/StringBuf.hpp"
#include <assert.h>
#include <cstdlib>
#include <cstdio>

stringbuf stringbuf::Make(usz Capacity)
{
    stringbuf Buf = {};
    Buf.Data = (u8 *)malloc(Capacity);
    Buf.Capacity = Capacity;
    Buf.Size = 0;
    return Buf;
}

void stringbuf::Reset()
{
    Size = 0;
}

void stringbuf::Free()
{
    free(Data);
}

str stringbuf::AddCstr(const_cstr Str)
{
    usz StrLength = strlen(Str) + 1;
    usz At = Size;
    if (Size + StrLength >= Capacity)
    {
        assert(false && "Unhandled: string buffer overflow");
    }
    Size += StrLength;

    memcpy(Data + At, Str, StrLength);
    return {Data + At, StrLength - 1};
}

str stringbuf::AddStr(str Str)
{
    usz StrLength = Str.Size;
    usz At = Size;
    if (Size + StrLength >= Capacity)
    {
        assert(false && "Unhandled: string buffer overflow");
    }
    Size += StrLength + 1;

    memcpy(Data + At, Str.Data, StrLength);
    Data[At + StrLength] = '\0';
    return {Data + At, StrLength};
}

str stringbuf::AddFormatV(const_cstr Format, va_list Args)
{
    usz StrLength = vsnprintf(NULL, 0, Format, Args);
    if (Size + StrLength >= Capacity)
    {
        assert(false && "Unhandled: string buffer overflow");
    }

    va_list ArgsCopy;
    va_copy(ArgsCopy, Args);
    vsnprintf((char*)Data + Size, StrLength, Format, ArgsCopy);
    va_end(ArgsCopy);
    Size += StrLength;
    return {Data + Size - StrLength, StrLength};
}

str stringbuf::AddFormat(const_cstr Format, ...)
{
    va_list Args;
    va_start(Args, Format);
    return AddFormatV(Format, Args);
    va_end(Args);
}
