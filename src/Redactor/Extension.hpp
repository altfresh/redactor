#ifndef REDACTOR_EXTENSION_HPP
#define REDACTOR_EXTENSION_HPP

#include "Basics/Defines.hpp"
#include "wasm3.h"

struct extension 
{
    M3Environment *Env;
    M3Runtime *Runtime;
    M3Module *Module;

    static extension Open(const char *Path);
    void Run();
    void Close();
};

#endif 