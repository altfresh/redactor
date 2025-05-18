#include <cstdlib>
#include <cmath>
#include "Redactor/ScreenCache.hpp"
#include "Basics/Fnv64.hpp"

#define CELL_SIZE 128

u64 GetCellCount(f32 Width, f32 Height)
{
    u64 CellsX = (u64)(Width / CELL_SIZE) + 1;
    u64 CellsY = (u64)(Height / CELL_SIZE) + 1;
    return CellsX * CellsY;
}

void InitScreenCache(u64 *Hashes, u64 CellsX, u64 CellsY)
{
    for (u64 CellY = 0; CellY < CellsY; CellY++)
    {
        for (u64 CellX = 0; CellX < CellsX; CellX++)
        {
            u64 CellIndex = CellY * CellsX + CellX;
            Hashes[CellIndex] = Fnv64_Init();
        }
    }
}

screen_cache screen_cache::Create(f32 Width, f32 Height)
{
    screen_cache Cache = {};
    u64 Cells = GetCellCount(Width, Height);

    Cache.HashesPrev = (u64*)calloc(Cells, sizeof(u64));
    Cache.HashesCurr = (u64*)calloc(Cells, sizeof(u64));
    Cache.CellsX = (u64)(Width / CELL_SIZE) + 1;
    Cache.CellsY = (u64)(Height / CELL_SIZE) + 1;
    InitScreenCache(Cache.HashesCurr, Cache.CellsX, Cache.CellsY);
    return Cache;
}

void screen_cache::Resize(f32 Width, f32 Height)
{
    u64 Cells = GetCellCount(Width, Height);

    free(HashesPrev);
    free(HashesCurr);

    // Can't use realloc because we need to invalidate the previous cache
    HashesPrev = (u64*)calloc(Cells, sizeof(u64));
    HashesCurr = (u64*)calloc(Cells, sizeof(u64));
    CellsX = (u64)(Width / CELL_SIZE) + 1;
    CellsY = (u64)(Height / CELL_SIZE) + 1;
    InitScreenCache(HashesCurr, CellsX, CellsY);
}

void screen_cache::Destroy()
{
    free(HashesPrev);
    free(HashesCurr);
}

void screen_cache::AddCommand(u64 Hash, rect Rect)
{
    u64 CellX0 = floor(Rect.x / CELL_SIZE);
    u64 CellY0 = floor(Rect.y / CELL_SIZE);
    u64 CellX1 = ceil((Rect.x + Rect.w) / CELL_SIZE);
    u64 CellY1 = ceil((Rect.y + Rect.h) / CELL_SIZE);

    CellX0 = Math::Clamp(CellX0, (u64)0, CellsX-1);
    CellX1 = Math::Clamp(CellX1, (u64)0, CellsX-1);
    CellY0 = Math::Clamp(CellY0, (u64)0, CellsY-1);
    CellY1 = Math::Clamp(CellY1, (u64)0, CellsY-1);

    for (u64 CellY = CellY0; CellY <= CellY1; CellY++)
    {
        for (u64 CellX = CellX0; CellX <= CellX1; CellX++)
        {
            u64 CellIndex = CellY * CellsX + CellX;
            HashesCurr[CellIndex] = Fnv64_U64(HashesCurr[CellIndex], Hash);
        }
    }
}

void screen_cache::Swap(std::function<void(u64 Hash, rect Rect)> Callback)
{
    for (u64 CellY = 0; CellY < CellsY; CellY++)
    {
        for (u64 CellX = 0; CellX < CellsX; CellX++)
        {
            u64 CellIndex = CellY * CellsX + CellX;
            if (HashesCurr[CellIndex] != HashesPrev[CellIndex])
            {
                Callback(HashesCurr[CellIndex], {(f32)CellX * CELL_SIZE, (f32)CellY * CELL_SIZE, CELL_SIZE, CELL_SIZE});
            }
        }
    }

    u64 *Temp = HashesPrev;
    HashesPrev = HashesCurr;
    HashesCurr = Temp;

    InitScreenCache(HashesCurr, CellsX, CellsY);
}
