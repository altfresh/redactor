#pragma once

#include "Basics/Defines.hpp"
#include "Basics/Vec.hpp"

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

  Vec<InlineObject> objects;
  Vec<SubLine> sub_lines;

  void Destroy();
};

InlineLayout LineLayout(Vec<InlineObject> &objects, F32 max_width);
