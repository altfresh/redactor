#include <cstdlib>
#include <cmath>
#include "ScreenCache.hpp"
#include "Basics/Fnv64.hpp"

#define CELL_SIZE 256

U64 GetCellCount(F32 Width, F32 Height)
{
    U64 CellsX = (U64)(Width / CELL_SIZE) + 1;
    U64 CellsY = (U64)(Height / CELL_SIZE) + 1;
    return CellsX * CellsY;
}

void InitScreenCache(U64 *Hashes, U64 CellsX, U64 CellsY)
{
    for (U64 CellY = 0; CellY < CellsY; CellY++)
    {
        for (U64 CellX = 0; CellX < CellsX; CellX++)
        {
            U64 CellIndex = CellY * CellsX + CellX;
            Hashes[CellIndex] = Fnv64::HashInit();
        }
    }
}

screen_cache screen_cache::Create(F32 Width, F32 Height)
{
    screen_cache Cache = {};
    U64 Cells = GetCellCount(Width, Height);

    Cache.HashesPrev = (U64*)calloc(Cells, sizeof(U64));
    Cache.HashesCurr = (U64*)calloc(Cells, sizeof(U64));
    Cache.CellsX = (U64)(Width / CELL_SIZE) + 1;
    Cache.CellsY = (U64)(Height / CELL_SIZE) + 1;
    InitScreenCache(Cache.HashesCurr, Cache.CellsX, Cache.CellsY);
    return Cache;
}

void screen_cache::Resize(F32 Width, F32 Height)
{
    U64 Cells = GetCellCount(Width, Height);

    free(HashesPrev);
    free(HashesCurr);

    // Can't use realloc because we need to invalidate the previous cache
    HashesPrev = (U64*)calloc(Cells, sizeof(U64));
    HashesCurr = (U64*)calloc(Cells, sizeof(U64));
    CellsX = (U64)(Width / CELL_SIZE) + 1;
    CellsY = (U64)(Height / CELL_SIZE) + 1;
    InitScreenCache(HashesCurr, CellsX, CellsY);
}

void screen_cache::Destroy()
{
    free(HashesPrev);
    free(HashesCurr);
}

void screen_cache::AddCommand(U64 Hash, rect Rect)
{
    U64 CellX0 = floor(Rect.x / CELL_SIZE);
    U64 CellY0 = floor(Rect.y / CELL_SIZE);
    U64 CellX1 = ceil((Rect.x + Rect.w) / CELL_SIZE);
    U64 CellY1 = ceil((Rect.y + Rect.h) / CELL_SIZE);

    CellX0 = Math::Clamp(CellX0, (U64)0, CellsX-1);
    CellX1 = Math::Clamp(CellX1, (U64)0, CellsX-1);
    CellY0 = Math::Clamp(CellY0, (U64)0, CellsY-1);
    CellY1 = Math::Clamp(CellY1, (U64)0, CellsY-1);

    for (U64 CellY = CellY0; CellY <= CellY1; CellY++) {
        for (U64 CellX = CellX0; CellX <= CellX1; CellX++) {
            U64 CellIndex = CellY * CellsX + CellX;
            HashesCurr[CellIndex] = Fnv64::HashU64(HashesCurr[CellIndex], Hash);
        }
    }
}

void screen_cache::Swap(Closure<void(U64 Hash, rect Rect)> Callback)
{
    for (U64 CellY = 0; CellY < CellsY; CellY++) {
        for (U64 CellX = 0; CellX < CellsX; CellX++) {
            U64 CellIndex = CellY * CellsX + CellX;
            if (HashesCurr[CellIndex] != HashesPrev[CellIndex]) {
                Callback(HashesCurr[CellIndex], {(F32)CellX * CELL_SIZE, (F32)CellY * CELL_SIZE, CELL_SIZE, CELL_SIZE});
            }
        }
    }

    U64 *Temp = HashesPrev;
    HashesPrev = HashesCurr;
    HashesCurr = Temp;

    InitScreenCache(HashesCurr, CellsX, CellsY);
}
