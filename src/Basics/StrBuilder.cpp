#include "StrBuilder.hpp"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define STR_BUILDER_DEFAULT_CAPACITY 1024

str_builder str_builder::Create()
{
    str_builder Result = {};
    Result.Data = (u8*)malloc(STR_BUILDER_DEFAULT_CAPACITY);
    assert(Result.Data != nullptr && "str_builder: malloc failed");
    Result.Size = 0;
    Result.Capacity = STR_BUILDER_DEFAULT_CAPACITY;
    return Result;
}

void str_builder::Destroy()
{
    free(Data);
    Data = nullptr;
    Size = 0;
    Capacity = 0;
}

void str_builder::Reserve(usz NewCapacity)
{
    if (NewCapacity > Capacity)
    {
        Data = (u8*)realloc(Data, NewCapacity);
        assert(Data != nullptr && "str_builder: realloc failed");
        Capacity = NewCapacity;
    }
}

void str_builder::Append(str Str)
{
    usz RequiredCapacity = Size + Str.Size + 1;
    if (RequiredCapacity > Capacity)
    {
        usz NewCapacity = RequiredCapacity * 3 / 2;
        Reserve(NewCapacity);
    }
    
    memcpy(Data + Size, Str.Data, Str.Size);
    Size += Str.Size;
    Data[Size] = '\0';
}

void str_builder::Append(u8 Ch)
{
    usz RequiredCapacity = Size + 1 + 1;
    if (RequiredCapacity > Capacity)
    {
        usz NewCapacity = RequiredCapacity * 3 / 2;
        Reserve(NewCapacity);
    }
    
    Data[Size] = Ch;
    Size++;
    Data[Size] = '\0';
}

str str_builder::ToStr()
{
    str Result = {};
    if (Data != nullptr)
    {
        Result.Data = Data;
        Result.Size = Size;
    }
    else
    {
        Result.Data = (u8*)"";
        Result.Size = 0;
    }
    return Result;
}
