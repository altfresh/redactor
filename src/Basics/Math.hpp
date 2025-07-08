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
    return !(this==other);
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

struct Vector2f : Vector2x<F32> {
  operator SDL_FPoint() const { return {x, y}; };
};

struct Vector2i : Vector2x<I64> {};