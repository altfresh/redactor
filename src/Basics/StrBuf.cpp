#include "Basics/StrBuf.hpp"
#include <assert.h>
#include <cstdlib>
#include <cstdio>
#include "Basics/Allocator.hpp"

strbuf strbuf::Create(usz Capacity)
{
    strbuf Buf = {};
    Buf.Data = (u8 *)malloc_allocator::Instance.Alloc(Capacity);
    Buf.Capacity = Capacity;
    Buf.Size = 0;
    return Buf;
}

void strbuf::Reset()
{
    Size = 0;
}

void strbuf::Destroy()
{
    malloc_allocator::Instance.Free(Data);
}

str strbuf::AddCstr(const_cstr Str)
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

str strbuf::AddStr(str Str)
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

str strbuf::AddFormatV(const_cstr Format, va_list Args)
{
    usz StrLength = vsnprintf(NULL, 0, Format, Args);
    if (Size + StrLength >= Capacity)
    {
        assert(false && "Unhandled: string buffer overflow");
    }

    va_list ArgsCopy;
    va_copy(ArgsCopy, Args);
    vsnprintf((char*)Data + Size, StrLength+1, Format, ArgsCopy);
    va_end(ArgsCopy);
    Size += StrLength;
    return {Data + Size - StrLength, StrLength};
}

str strbuf::AddFormat(const_cstr Format, ...)
{
    va_list Args;
    va_start(Args, Format);
    str Result = AddFormatV(Format, Args);
    va_end(Args);
    return Result;
}
