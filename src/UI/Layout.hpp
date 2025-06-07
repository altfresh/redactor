#ifndef LAYOUT_HPP
#define LAYOUT_HPP

#include "Basics/Defines.hpp"
#include "UI/Builder.hpp"

#define LAYOUT_DIMENSION_MAX 1e10f
#define LAYOUT_DIMENSION_MIN -1e10f

struct FlexDimension
{
  F32 proportion;
  F32 size;
  F32 min_size;
  F32 max_size;
};

struct LayoutTableTest
{
  Vector2d *table;
  UZ width;
  UZ height;
  UZ index;

  void Create(UZ width, UZ height);
  /* returns the index of the new element */
  UZ Put(Vector2d size);
  rect *GetRects();
  void Destroy();
};

struct FlexDimension2d
{
  FlexDimension x;
  FlexDimension y;
};

struct LayoutResultObj
{
  rect rect;
  ui_builder_element *element;
  FlexDimension2d size;
  LayoutResultObj *child;
  LayoutResultObj *next;
};

struct LayoutResult
{
  LayoutResultObj *results;
  UZ count;
};

auto FitProportionsToSize(FlexDimension *dimensions, UZ count, F32 size) -> void;
auto FitSizesToMinMax(FlexDimension *dimensions, UZ count) -> void;
auto FitLayoutDimensions(FlexDimension *dimensions, UZ count, F32 size) -> void;
auto CalculateAutoSize(FlexDimension *dimensions, UZ count) -> F32;
auto CalculateMaxSize(FlexDimension *dimensions, UZ count) -> F32;

LayoutResult Layout(UiBuilderResult *result, F32 scale);

#endif // LAYOUT_HPP
