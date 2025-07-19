#pragma once

#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include <vector>

struct SubLine
{
  F32 height;
  F32 width;
  F32 offset_y;
};

struct InlineObject
{
  // Input
  Vector2f size;

  // Calculated
  Vector2f position; // position of the object
  I32 sub_line; // sub-line index like wrapped words
  I32 sub_line_index; // index of the object in the sub-line
};

struct InlineLayout
{
  Vector2f size;

  std::vector<InlineObject> objects;
  std::vector<SubLine> sub_lines;
};

InlineLayout LineLayout(std::vector<InlineObject> &objects, F32 max_width);
