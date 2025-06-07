#include <cassert>
#include <cstddef>
#include <cstdio>
#include "UI/Layout.hpp"
#include "Basics/Defines.hpp"
#include "UI/Builder.hpp"

void FitProportionsToSize(FlexDimension *dimensions, UZ count, F32 size)
{
  F32 total_size_taken = 0;
  F32 total_proportion = 0;
  for (UZ i = 0; i < count; i++) {
    total_size_taken += dimensions[i].size;
    total_proportion += dimensions[i].proportion;
  }

  if (total_proportion == 0.0f) {
    total_proportion = 1.0f;
  }

  F32 fitting_size = size - total_size_taken;
  for (UZ i = 0; i < count; i++) {
    dimensions[i].size += (dimensions[i].proportion / total_proportion) * fitting_size;
    total_size_taken += dimensions[i].size;
  }
}

void FitSizesToMinMax(FlexDimension *dimensions, UZ count)
{
  for (UZ i = 0; i < count; i++) {
    if (dimensions[i].size < dimensions[i].min_size)  {
      dimensions[i].size = dimensions[i].min_size;
      dimensions[i].proportion = 0.0f; // Final size is decided!
    } else if (dimensions[i].size > dimensions[i].max_size) {
      dimensions[i].size = dimensions[i].max_size;
      dimensions[i].proportion = 0.0f; // Final size is decided!
    }
  }
}

void FitLayoutdimensions(FlexDimension *dimensions, UZ count, F32 size)
{
  FitProportionsToSize(dimensions, count, size);
  FitSizesToMinMax(dimensions, count);
  FitProportionsToSize(dimensions, count, size);
}

F32 CalculateAutoSize(FlexDimension *dimensions, UZ count)
{
  F32 total_size_taken = 0;
  
  for (UZ i = 0; i < count; i++) {
    total_size_taken += dimensions[i].size;
  }

  return total_size_taken;
}

F32 Calculatemax_size(FlexDimension *dimensions, UZ count)
{
  F32 max_size = LAYOUT_DIMENSION_MIN;
  for (UZ i = 0; i < count; i++) {
    if (dimensions[i].size > max_size) {
      max_size = dimensions[i].size;
    }
  }

  return max_size;
}

void LayoutTableTest::Create(UZ width, UZ height)
{
  this->width = width;
  this->height = height;
  this->table = (Vector2d *)calloc(width * height, sizeof(Vector2d));
}

UZ LayoutTableTest::Put(Vector2d size)
{
  UZ index = this->index++; 
  this->table[index] = size;
  return index;
}

rect *LayoutTableTest::GetRects()
{
  if (this->index < this->width * this->height) {
    assert(false && "Not enough elements in the table");
  }

  rect *Rects = (rect *)calloc(this->index, sizeof(rect));
  FlexDimension *dimensions_x = (FlexDimension *)calloc(this->width, sizeof(FlexDimension));
  FlexDimension *dimensions_y = (FlexDimension *)calloc(this->height, sizeof(FlexDimension));

  for (UZ i = 0; i < this->height; i++) {
    for (UZ j = 0; j < this->width; j++) {
      dimensions_x[j].min_size = Math::Max(dimensions_x[j].min_size, this->table[i * this->width + j].x);
    }
  }

  for (UZ i = 0; i < this->width; i++)
  {
    for (UZ j = 0; j < this->height; j++)
    {
      dimensions_y[j].min_size = Math::Max(dimensions_y[j].min_size, this->table[j * this->width + i].y);
    }
  }

  FitLayoutdimensions(dimensions_x, this->width, CalculateAutoSize(dimensions_x, this->width));
  FitLayoutdimensions(dimensions_y, this->height, CalculateAutoSize(dimensions_y, this->height));

  F32 X = 0;
  for (UZ i = 0; i < this->width; i++)
  {
    F32 Y = 0;
    for (UZ j = 0; j < this->height; j++)
    {
      Rects[j * this->width + i] = {X, Y, dimensions_x[i].size, dimensions_y[j].size};
      Y += dimensions_y[j].size;
    }
    X += dimensions_x[i].size;
  }

  free(dimensions_x);
  free(dimensions_y);

  return Rects;
}

void LayoutTableTest::Destroy()
{
  free(this->table);
}

static LayoutResultObj *_AddResultObj(LayoutResult *Result)
{
  return &Result->results[Result->count++];
}

UZ ChildCount(ui_builder_element *Element)
{
  // TODO: Get rid of iteration here.
  UZ Count = 0;

  for (ui_builder_element *Child = Element->Child; Child; Child = Child->Next)
  {
    Count++;
  }

  return Count;
}

void PrintFlexDimension(FlexDimension *dimension)
{
  printf("Size: %f, MinSize: %f, max_size: %f, Proportion: %f\n", dimension->size, dimension->min_size, dimension->max_size, dimension->proportion);
}

LayoutResultObj *LayoutCalcAutoSize(LayoutResult *Result, ui_builder_element *Element)
{
  FlexDimension2d Mydimensions = { 0 };
  Mydimensions.x.max_size = LAYOUT_DIMENSION_MAX;
  Mydimensions.x.max_size = LAYOUT_DIMENSION_MAX;

  if (Element->W.Type == UiDimension::type::Px)
  {
    F32 Width = Element->W.Value;
    Mydimensions.x.min_size = Width;
    Mydimensions.x.max_size = Width;
    Mydimensions.x.size = Width;
  }
  if (Element->H.Type == UiDimension::type::Px)
  {
    F32 Height = Element->H.Value;
    Mydimensions.y.min_size = Height;
    Mydimensions.y.max_size = Height;
    Mydimensions.y.size = Height;
  }

  if (Element->W.Type == UiDimension::type::Proportion)
  {
    Mydimensions.x.proportion = Element->W.Value;
  }
  if (Element->H.Type == UiDimension::type::Proportion)
  {
    Mydimensions.x.proportion = Element->H.Value;
  }

  LayoutResultObj *Obj = _AddResultObj(Result);
  LayoutResultObj *Current = nullptr;
  for (ui_builder_element *Child = Element->Child; Child; Child = Child->Next)
  {
    LayoutResultObj *ChildResult = LayoutCalcAutoSize(Result, Child);
    if (Current == nullptr)
    {
      Obj->child = ChildResult;
      Current = ChildResult;
    }
    else
    {
      Current->next = ChildResult;
      Current = ChildResult;
    }

    switch (Element->LayoutType)
    {
    case ui_layout_type::Row:
      Mydimensions.x.size += ChildResult->size.x.size;
      Mydimensions.y.size = Math::Max(ChildResult->size.y.size, Mydimensions.y.size);
      break;
    case ui_layout_type::Column:
      Mydimensions.y.size += ChildResult->size.y.size;
      Mydimensions.x.size = Math::Max(ChildResult->size.x.size, Mydimensions.x.size);
      break;
    case ui_layout_type::Screen:
      break;
    default:
      assert(false && "TODO!");
    }
  }

  Mydimensions.x.size += Element->PaddingX * 2;
  Mydimensions.y.size += Element->PaddingY * 2;

  Obj->element = Element;
  Obj->size = Mydimensions;
  return Obj;
}

void LayoutFitProportions(LayoutResultObj *Obj)
{
  FlexDimension *dimensions = (FlexDimension *)calloc(ChildCount(Obj->element), sizeof(FlexDimension));
  UZ Index = 0;

  F32 InnerWidth = Obj->size.x.size - Obj->element->PaddingX * 2;
  F32 InnerHeight = Obj->size.y.size - Obj->element->PaddingY * 2;

  switch (Obj->element->LayoutType)
  {
  case ui_layout_type::Row:
    for (LayoutResultObj *child = Obj->child; child; child = child->next)
    {
      FitLayoutdimensions(&child->size.y, 1, InnerHeight);
      dimensions[Index++] = child->size.x;
    }

    FitLayoutdimensions(dimensions, Index, InnerWidth);

    Index = 0;
    for (LayoutResultObj *Child = Obj->child; Child; Child = Child->next)
    {
      Child->size.x = dimensions[Index++];
      LayoutFitProportions(Child);
    }
    break;
  case ui_layout_type::Column:
    for (LayoutResultObj *Child = Obj->child; Child; Child = Child->next)
    {
      FitLayoutdimensions(&Child->size.x, 1, InnerWidth);
      dimensions[Index++] = Child->size.y;
    }

    FitLayoutdimensions(dimensions, Index, InnerHeight);

    Index = 0;
    for (LayoutResultObj *Child = Obj->child; Child; Child = Child->next)
    {
      Child->size.x = dimensions[Index++];
      LayoutFitProportions(Child);
    }
    break;
  case ui_layout_type::Screen:
    for (LayoutResultObj *Child = Obj->child; Child; Child = Child->next)
    {
      FitLayoutdimensions(&Child->size.x, 1, InnerWidth);
      FitLayoutdimensions(&Child->size.y, 1, InnerHeight);
      LayoutFitProportions(Child);
    }
    break;
  default:
    assert(false && "TODO!");
  }
  free(dimensions);
}

void LayoutPosition(LayoutResultObj *Obj, Vector2d Offset)
{
  F32 InnerWidth = Obj->size.x.size - Obj->element->PaddingX * 2;
  F32 InnerHeight = Obj->size.y.size - Obj->element->PaddingY * 2;

  F32 OffsetX = Offset.x + Obj->element->PaddingX;
  F32 OffsetY = Offset.y + Obj->element->PaddingY;

  for (LayoutResultObj *Child = Obj->child; Child; Child = Child->next)
  {
    F32 AlignOffsX = (InnerWidth - Child->size.x.size) * Obj->element->AlignX;
    F32 AlignOffsY = (InnerHeight - Child->size.y.size) * Obj->element->AlignY;

    switch (Obj->element->LayoutType) {
    case ui_layout_type::Row:
      LayoutPosition(Child, {OffsetX + AlignOffsX, OffsetY + AlignOffsY});
      OffsetX += Child->size.x.size;
      break;
    case ui_layout_type::Column:
      LayoutPosition(Child, {OffsetX + AlignOffsX, OffsetY + AlignOffsY});
      OffsetY += Child->size.y.size;
      break;
    case ui_layout_type::Screen:
      LayoutPosition(Child, {OffsetX + AlignOffsX, OffsetY + AlignOffsY});
      break;
    default:
      assert(false && "TODO!");
    }
  }
  
  Obj->rect = {Offset.x, Offset.y, Obj->size.x.size, Obj->size.y.size};
}

void LayoutScale(LayoutResultObj *Obj, F32 Scale)
{
  Obj->rect.x *= Scale;
  Obj->rect.y *= Scale;
  Obj->rect.w *= Scale;
  Obj->rect.h *= Scale;
  for (LayoutResultObj *Child = Obj->child; Child; Child = Child->next) {
    LayoutScale(Child, Scale);
  }
}

LayoutResult Layout(UiBuilderResult *BuilderResult, F32 Scale)
{
  LayoutResult result = {};
  result.results = (LayoutResultObj *)calloc(BuilderResult->ElementCount, sizeof(LayoutResultObj));
  LayoutResultObj *root = LayoutCalcAutoSize(&result, BuilderResult->Root);
  root->size.x.size = root->size.x.min_size;
  root->size.y.size = root->size.y.min_size;
  LayoutFitProportions(root);
  LayoutPosition(root, {0, 0});
  LayoutScale(root, Scale);


  return result;
}
