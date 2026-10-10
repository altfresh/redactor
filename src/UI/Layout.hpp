#include "Basics/Box.hpp"
#pragma once

#include "Basics/Math.hpp"
#include "UI/Builder.hpp"
#include "UI/Focus.hpp"
#include <vector>

#define LAYOUT_DIMENSION_MAX 1e10f
#define LAYOUT_DIMENSION_MIN -1e10f

struct FlexDimension
{
  F32 proportion;
  F32 content;
  F32 size;
  F32 min_size;
  F32 max_size;
};

template <class T>
struct Tracked
{
  U64 id;
  T value;
  
  inline
  Tracked() {}

  inline
  Tracked(U64 _id, T _value) : id(_id), value(_value) {}

  template <class T2>
  auto Derive(T2 val) -> Tracked<T2> 
  {
    return Tracked<T2>(id, val);
  }
};

struct LayoutTable
{
  std::vector<Tracked<Vector2f>> table;
  UZ width;
  UZ height;
  UZ index=0;

  LayoutTable(UZ width, UZ height);

  /* returns the index of the new element */
  UZ Put(Tracked<Vector2f> size);
  std::vector<Tracked<Rect>> GetRects();
};

struct FlexDimension2d
{
  FlexDimension x;
  FlexDimension y;
};

struct LayoutResultObj
{
  Rect rect;
  bool clipped;
  Rect clip_rect;
  UiBuilderElement *element;
  FlexDimension2d size;
  LayoutResultObj *child;
  LayoutResultObj *next;
  UZ end; // the index after its last descendant's in LayoutResult::results
};

struct LayoutResult
{
  ArrayBox<LayoutResultObj> results;
  UZ count;
};

auto FitProportionsToSize(FlexDimension *dimensions, UZ count, F32 size) -> void;
auto FitSizesToMinMax(FlexDimension *dimensions, UZ count) -> void;
auto FitLayoutDimensions(FlexDimension *dimensions, UZ count, F32 size) -> void;
auto CalculateAutoSize(FlexDimension *dimensions, UZ count) -> F32;
auto CalculateMaxSize(FlexDimension *dimensions, UZ count) -> F32;

LayoutResult Layout(UiBuilderResult *result, FocusManager *focus, F32 scale);
