#include "Basics/StringBuf.hpp"
#include <assert.h>
#include <cstdlib>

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
    usz StrLength = strlen(Str);
    usz At = Size;
    if (Size + StrLength >= Capacity)
    {
        assert(false && "Unhandled: string buffer overflow");
    }
    memcpy(Data + Size, Str, StrLength + 1);
    Size += StrLength + 1;
    return {Data + At, StrLength};
}

str stringbuf::AddStr(str Str)
{
    return AddCstr((const_cstr)Str.Data);
}


