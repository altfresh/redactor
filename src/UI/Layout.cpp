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

void FitLayoutDimensions(FlexDimension *dimensions, UZ count, F32 size)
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

Rect *LayoutTableTest::GetRects()
{
  if (this->index < this->width * this->height) {
    assert(false && "Not enough elements in the table");
  }

  Rect *rects = (Rect *)calloc(this->index, sizeof(Rect));
  FlexDimension *dimensions_x = (FlexDimension *)calloc(this->width, sizeof(FlexDimension));
  FlexDimension *dimensions_y = (FlexDimension *)calloc(this->height, sizeof(FlexDimension));

  for (UZ i = 0; i < this->height; i++) {
    for (UZ j = 0; j < this->width; j++) {
      dimensions_x[j].min_size = Math::Max(dimensions_x[j].min_size, this->table[i * this->width + j].x);
    }
  }

  for (UZ i = 0; i < this->width; i++) {
    for (UZ j = 0; j < this->height; j++) {
      dimensions_y[j].min_size = Math::Max(dimensions_y[j].min_size, this->table[j * this->width + i].y);
    }
  }

  FitLayoutDimensions(dimensions_x, this->width, CalculateAutoSize(dimensions_x, this->width));
  FitLayoutDimensions(dimensions_y, this->height, CalculateAutoSize(dimensions_y, this->height));

  F32 x = 0;
  for (UZ i = 0; i < this->width; i++) {
    F32 y = 0;
    for (UZ j = 0; j < this->height; j++) {
      rects[j * this->width + i] = {x, y, dimensions_x[i].size, dimensions_y[j].size};
      y += dimensions_y[j].size;
    }
    x += dimensions_x[i].size;
  }

  free(dimensions_x);
  free(dimensions_y);

  return rects;
}

void LayoutTableTest::Destroy()
{
  free(this->table);
}

static LayoutResultObj *_AddResultObj(LayoutResult *Result)
{
  return &Result->results[Result->count++];
}

UZ ChildCount(UiBuilderElement *element)
{
  // TODO: Get rid of iteration here.
  UZ count = 0;

  for (UiBuilderElement *child = element->child; child; child = child->next) {
    count++;
  }

  return count;
}

void PrintFlexDimension(FlexDimension *dimension)
{
  printf("Size: %f, MinSize: %f, max_size: %f, Proportion: %f\n", dimension->size, dimension->min_size, dimension->max_size, dimension->proportion);
}

LayoutResultObj *LayoutCalcAutoSize(LayoutResult *result, UiBuilderElement *element)
{
  FlexDimension2d my_dimensions = { 0 };
  my_dimensions.x.max_size = LAYOUT_DIMENSION_MAX;
  my_dimensions.y.max_size = LAYOUT_DIMENSION_MAX;

  if (element->w.type == UiDimension::Type::PX) {
    F32 Width = element->w.value;
    my_dimensions.x.min_size = Width;
    my_dimensions.x.max_size = Width;
    my_dimensions.x.size = Width;
  }
  if (element->h.type == UiDimension::Type::PX) {
    F32 Height = element->h.value;
    my_dimensions.y.min_size = Height;
    my_dimensions.y.max_size = Height;
    my_dimensions.y.size = Height;
  }

  if (element->w.type == UiDimension::Type::PROPORTION) {
    my_dimensions.x.proportion = element->w.value;
  }
  if (element->h.type == UiDimension::Type::PROPORTION) {
    my_dimensions.y.proportion = element->h.value;
  }

  LayoutResultObj *obj = _AddResultObj(result);
  LayoutResultObj *current = nullptr;
  for (UiBuilderElement *child = element->child; child; child = child->next)
  {
    LayoutResultObj *child_result = LayoutCalcAutoSize(result, child);
    if (current == nullptr) {
      obj->child = child_result;
      current = child_result;
    } else {
      current->next = child_result;
      current = child_result;
    }

    switch (element->layout_type) {
    case UiLayoutType::ROW:
      my_dimensions.x.size += child_result->size.x.size;
      my_dimensions.y.size = Math::Max(child_result->size.y.size, my_dimensions.y.size);
      break;
    case UiLayoutType::COLUMN:
      my_dimensions.y.size += child_result->size.y.size;
      my_dimensions.x.size = Math::Max(child_result->size.x.size, my_dimensions.x.size);
      break;
    case UiLayoutType::SCREEN:
      break;
    default:
      assert(false && "TODO!");
    }
  }

  my_dimensions.x.size += element->padding_x * 2;
  my_dimensions.y.size += element->padding_y * 2;

  obj->element = element;
  obj->size = my_dimensions;
  return obj;
}

void LayoutFitProportions(LayoutResultObj *obj)
{
  FlexDimension *dimensions = (FlexDimension *)calloc(ChildCount(obj->element), sizeof(FlexDimension));
  UZ index = 0;

  F32 inner_width = obj->size.x.size - obj->element->padding_x * 2;
  F32 inner_height = obj->size.y.size - obj->element->padding_y * 2;

  switch (obj->element->layout_type) {
  case UiLayoutType::ROW:
    for (LayoutResultObj *child = obj->child; child; child = child->next) {
      FitLayoutDimensions(&child->size.y, 1, inner_height);
      dimensions[index++] = child->size.x;
    }

    FitLayoutDimensions(dimensions, index, inner_width);

    index = 0;
    for (LayoutResultObj *child = obj->child; child; child = child->next) {
      child->size.x = dimensions[index++];
      LayoutFitProportions(child);
    }
    break;
  case UiLayoutType::COLUMN:
    for (LayoutResultObj *child = obj->child; child; child = child->next) {
      FitLayoutDimensions(&child->size.x, 1, inner_width);
      dimensions[index++] = child->size.y;
    }

    FitLayoutDimensions(dimensions, index, inner_height);

    index = 0;
    for (LayoutResultObj *child = obj->child; child; child = child->next) {
      child->size.y = dimensions[index++];
      LayoutFitProportions(child);
    }
    break;
  case UiLayoutType::SCREEN:
    for (LayoutResultObj *child = obj->child; child; child = child->next) {
      FitLayoutDimensions(&child->size.x, 1, inner_width);
      FitLayoutDimensions(&child->size.y, 1, inner_height);
      LayoutFitProportions(child);
    }
    break;
  default:
    assert(false && "TODO!");
  }
  free(dimensions);
}

void LayoutPosition(LayoutResultObj *obj, Vector2d offset)
{
  F32 inner_width = obj->size.x.size - obj->element->padding_x * 2;
  F32 inner_height = obj->size.y.size - obj->element->padding_y * 2;

  F32 offset_x = offset.x + obj->element->padding_x;
  F32 offset_y = offset.y + obj->element->padding_y;

  for (LayoutResultObj *child = obj->child; child; child = child->next) {
    F32 align_offs_x = (inner_width - child->size.x.size) * obj->element->align_x;
    F32 align_offs_y = (inner_height - child->size.y.size) * obj->element->align_y;

    switch (obj->element->layout_type) {
    case UiLayoutType::ROW:
      LayoutPosition(child, {offset_x + align_offs_x, offset_y + align_offs_y});
      offset_x += child->size.x.size;
      break;
    case UiLayoutType::COLUMN:
      LayoutPosition(child, {offset_x + align_offs_x, offset_y + align_offs_y});
      offset_y += child->size.y.size;
      break;
    case UiLayoutType::SCREEN:
      LayoutPosition(child, {offset_x + align_offs_x, offset_y + align_offs_y});
      break;
    default:
      assert(false && "TODO!");
    }
  }

  obj->rect = {offset.x, offset.y, obj->size.x.size, obj->size.y.size};
}

void LayoutScale(LayoutResultObj *obj, F32 scale)
{
  obj->rect.x *= scale;
  obj->rect.y *= scale;
  obj->rect.w *= scale;
  obj->rect.h *= scale;
  for (LayoutResultObj *child = obj->child; child; child = child->next) {
    LayoutScale(child, scale);
  }
}

LayoutResult Layout(UiBuilderResult *builder_result, F32 scale)
{
  LayoutResult result = {};
  result.results = (LayoutResultObj *)calloc(builder_result->element_count, sizeof(LayoutResultObj));
  LayoutResultObj *root = LayoutCalcAutoSize(&result, builder_result->root);
  root->size.x.size = root->size.x.min_size;
  root->size.y.size = root->size.y.min_size;
  LayoutFitProportions(root);
  LayoutPosition(root, {0, 0});
  LayoutScale(root, scale);

  return result;
}
