#ifndef REDACTOR_HPP
#define REDACTOR_HPP

#include "Basics/Defines.hpp"

struct redactor
{
    redactor Create();
    void Destroy();
    void Event(SDL_Event *Event);
    void Frame();
};

#endif

