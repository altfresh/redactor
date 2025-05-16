#ifndef REDACTOR_DYNAMIC_STR_HPP
#define REDACTOR_DYNAMIC_STR_HPP

#include "Defines.hpp"

struct str_builder
{
    u8* Data;
    usz Size;
    usz Capacity;

    static str_builder Create();
    void Destroy();

    void Reserve(usz NewCapacity);
    void Append(str Str);
    void Append(u8 Ch);
    str ToStr();
};

#endif