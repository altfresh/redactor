#include "Basics/StringBuf.hpp"
#include <cstdlib>

stringbuf stringbuf::Make(usz Capacity)
{
    stringbuf Buf = {};
    Buf.Data = (u8 *)calloc(Capacity, sizeof(u8));
    Buf.Capacity = Capacity;
    Buf.Size = 0;
    return Buf;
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
        Capacity *= 2;
        Data = (u8 *)realloc(Data, Capacity);
    }
    memcpy(Data + Size, Str, StrLength + 1);
    Size += StrLength + 1;
    return {Data + At, StrLength};
}

str stringbuf::AddStr(str Str)
{
    if (Size + Str.Size >= Capacity)
    {
        Capacity *= 2;
        Data = (u8 *)realloc(Data, Capacity);
    }
    memcpy(Data + Size, Str.Data, Str.Size);
    Size += Str.Size;
    return {Data + Size - Str.Size, Str.Size};
}


