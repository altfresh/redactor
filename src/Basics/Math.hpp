#pragma once

#include "SDL3/SDL_rect.h"
#include "Types.hpp"

template <class T>
struct Vector2x
{
  T x;
  T y;

  constexpr
  bool operator==(const Vector2x &other) const {
    return this->x==other.x && this->y==other.y;
  }

  constexpr
  bool operator!=(const Vector2x &other) const {
    return !(*this==other);
  }

  constexpr
  Vector2x operator+(const Vector2x &other) const {
    return {this->x+other.x, this->y+other.y};
  }

  constexpr
  Vector2x operator-(const Vector2x &other) const {
    return {this->x-other.x, this->y-other.y};
  }

  constexpr
  Vector2x operator*(const Vector2x &other) const {
    return {this->x*other.x, this->y*other.y};
  }

  constexpr
  Vector2x operator*(const T other) const {
    return {this->x*other, this->y*other};
  }

  constexpr
  Vector2x operator/(const Vector2x &other) const {
    return {this->x/other.x, this->y/other.y};
  }

  constexpr
  Vector2x operator/(const T other) const {
    return {this->x/other, this->y/other};
  }
};

struct Vector2f : public Vector2x<F32>
{
  operator SDL_FPoint() const { return {x, y}; };
};

struct Vector2i : public Vector2x<I64>
{

};

struct Rect : public SDL_FRect 
{
  constexpr
  Rect Inflate(F32 by)
  {
    return Rect{x-by, y-by, w+by*2, h+by*2};
  }
};

namespace Math
{

template <typename T>
T Min(T value, T min)
{
  return value < min ? value : min;
}

template <typename T>
T Max(T value, T max)
{
  return value > max ? value : max;
}

template <typename T>
T Clamp(T value, T min, T max)
{
  if (value < min) {
    return min;
  } else if (value > max) {
    return max;
  }
  return value;
}

template <typename T>
T ClampPeg(T value, T min, T max)
{
  if (max < min) {
    return min;
  }

  if (value < min) {
    return min;
  } else if (value > max) {
    return max;
  }
  return value;
}

static inline constexpr bool InArrayBounds(UZ value, UZ length)
{
  return value < length;
}

};