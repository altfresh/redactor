#ifndef REDACTOR_SCREEN_CACHE_HPP
#define REDACTOR_SCREEN_CACHE_HPP

#include <functional>
#include "Basics/Defines.hpp"

struct screen_cache
{
    u64 *HashesPrev;
    u64 *HashesCurr;
    u64 CellsX;
    u64 CellsY;

    static screen_cache Create(f32 Width, f32 Height);
    void Resize(f32 Width, f32 Height);
    void Destroy();

    void AddCommand(u64 Hash, rect Rect);
    void Swap(std::function<void(u64 Hash, rect Rect)> Callback);
};

#endif

