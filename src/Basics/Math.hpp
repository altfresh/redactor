#pragma once

#include "Types.hpp"

struct Vector2i
{
  I64 x;
  I64 y;
};

inline
bool operator== (Vector2i &a, Vector2i &b) {
  return a.x==b.x && a.y==b.y;
}