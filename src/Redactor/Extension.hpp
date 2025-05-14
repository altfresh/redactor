#ifndef REDACTOR_EXTENSION_HPP
#define REDACTOR_EXTENSION_HPP

#include "Basics/Defines.hpp"
#include "Basics/StringBuf.hpp"

struct extension
{
    str Name;
    str Path;
    bool IsEnabled;
};

struct extension_host
{
    extension *Extensions;
    usz ExtensionCount;
    stringbuf StrBuf;

    static extension_host Create();
    void Destroy();
    void LoadDirectory(str Path);
};

#endif 