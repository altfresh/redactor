/* inspired by rxi's cached renderer */

#include <cstdlib>
#include <cmath>
#include "ScreenCache.hpp"
#include "Basics/Fnv64.hpp"

#define CELL_SIZE 256

U64 GetCellCount(F32 width, F32 height)
{
  U64 cells_x = (U64)(width / CELL_SIZE) + 1;
  U64 cells_y = (U64)(height / CELL_SIZE) + 1;
  return cells_x * cells_y;
}

void InitScreenCache(U64 *hashes, U64 cells_x, U64 cells_y)
{
  for (U64 cell_y = 0; cell_y < cells_y; cell_y++) {
    for (U64 cell_x = 0; cell_x < cells_x; cell_x++) {
      U64 cell_index = cell_y * cells_x + cell_x;
      hashes[cell_index] = Fnv64::HashInit();
    }
  }
}

ScreenCache ScreenCache::Create(F32 width, F32 height)
{
  ScreenCache cache = {};
  U64 cells = GetCellCount(width, height);

  cache.hashes_prev = (U64*)calloc(cells, sizeof(U64));
  cache.hashes_curr = (U64*)calloc(cells, sizeof(U64));
  cache.cells_x = (U64)(width / CELL_SIZE) + 1;
  cache.cells_y = (U64)(height / CELL_SIZE) + 1;
  InitScreenCache(cache.hashes_curr, cache.cells_x, cache.cells_y);
  return cache;
}

void ScreenCache::Resize(F32 width, F32 height)
{
  U64 cells = GetCellCount(width, height);

  free(hashes_prev);
  free(hashes_curr);

  // Can't use realloc because we need to invalidate the previous cache
  hashes_prev = (U64*)calloc(cells, sizeof(U64));
  hashes_curr = (U64*)calloc(cells, sizeof(U64));
  cells_x = (U64)(width / CELL_SIZE) + 1;
  cells_y = (U64)(height / CELL_SIZE) + 1;
  InitScreenCache(hashes_curr, cells_x, cells_y);
}

void ScreenCache::Destroy()
{
  free(hashes_prev);
  free(hashes_curr);
}

void ScreenCache::AddCommand(U64 hash, Rect rect)
{
  I64 cell_x0 = floor(rect.x / CELL_SIZE);
  I64 cell_y0 = floor(rect.y / CELL_SIZE);
  I64 cell_x1 = ceil((rect.x + rect.w) / CELL_SIZE);
  I64 cell_y1 = ceil((rect.y + rect.h) / CELL_SIZE);

  cell_x0 = Math::Clamp(cell_x0, (I64)0, (I64)cells_x-1);
  cell_x1 = Math::Clamp(cell_x1, (I64)0, (I64)cells_x-1);
  cell_y0 = Math::Clamp(cell_y0, (I64)0, (I64)cells_y-1);
  cell_y1 = Math::Clamp(cell_y1, (I64)0, (I64)cells_y-1);

  for (U64 cell_y = cell_y0; cell_y <= cell_y1; cell_y++) {
    for (U64 cell_x = cell_x0; cell_x <= cell_x1; cell_x++) {
      U64 cell_index = cell_y * cells_x + cell_x;
      hashes_curr[cell_index] = Fnv64::HashU64(hashes_curr[cell_index], hash);
    }
  }
}

void ScreenCache::Swap(std::function<void(U64 hash, Rect rect)> callback)
{
  for (U64 cell_y = 0; cell_y < cells_y; cell_y++) {
    for (U64 cell_x = 0; cell_x < cells_x; cell_x++) {
      U64 cell_index = cell_y * cells_x + cell_x;
      if (hashes_curr[cell_index] != hashes_prev[cell_index]) {
        callback(hashes_curr[cell_index], {(F32)cell_x * CELL_SIZE, (F32)cell_y * CELL_SIZE, CELL_SIZE, CELL_SIZE});
      }
    }
  }

  U64 *temp = hashes_prev;
  hashes_prev = hashes_curr;
  hashes_curr = temp;

  InitScreenCache(hashes_curr, cells_x, cells_y);
}
