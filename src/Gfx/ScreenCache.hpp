#ifndef REDACTOR_SCREEN_CACHE_HPP
#define REDACTOR_SCREEN_CACHE_HPP

#include <functional>
#include "Basics/Defines.hpp"

struct screen_cache
{
    U64 *HashesPrev;
    U64 *HashesCurr;
    U64 CellsX;
    U64 CellsY;

    static screen_cache Create(F32 Width, F32 Height);
    void Resize(F32 Width, F32 Height);
    void Destroy();

    void AddCommand(U64 Hash, rect Rect);
    void Swap(Closure<void(U64 Hash, rect Rect)> Callback);
};

#endif

