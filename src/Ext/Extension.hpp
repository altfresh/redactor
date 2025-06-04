#ifndef REDACTOR_EXTENSION_HPP
#define REDACTOR_EXTENSION_HPP

#include "Basics/Defines.hpp"
#include "Basics/StrBuf.hpp"

struct extension
{
    Str Name;
    Str Path;
    bool IsEnabled;
};

struct extension_host
{
    extension *Extensions;
    UZ ExtensionCount;
    StrBuf str_buf;

    static extension_host Create();
    void Destroy();
    void LoadDirectory(Str Path);
};

#endif 