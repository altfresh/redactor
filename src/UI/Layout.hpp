#ifndef LAYOUT_HPP
#define LAYOUT_HPP

#include "Basics/Defines.hpp"
#include "UI/Builder.hpp"

#define LAYOUT_DIMENSION_MAX 1e10f
#define LAYOUT_DIMENSION_MIN -1e10f

struct flex_dimension
{
    f32 Proportion;
    f32 Size;
    f32 MinSize;
    f32 MaxSize;
};

struct layout_table_test
{
    vector2d *Table;
    usz Width;
    usz Height;
    usz Index;

    void Create(usz Width, usz Height);
    // returns the index of the new element
    usz Put(vector2d Size);
    rect *GetRects();
    void Destroy();
};

struct flex_dimension_2d
{
    flex_dimension X;
    flex_dimension Y;
};

struct layout_result_obj
{
    rect Rect;
    ui_builder_element *Element;
    flex_dimension_2d Size;
    layout_result_obj *Child;
    layout_result_obj *Next;
};

struct layout_result
{
    layout_result_obj *Results;
    usz Count;
};

void FitProportionsToSize(flex_dimension *Dimensions, usz Count, f32 Size);
void FitSizesToMinMax(flex_dimension *Dimensions, usz Count);
void FitLayoutDimensions(flex_dimension *Dimensions, usz Count, f32 Size);
f32 CalculateAutoSize(flex_dimension *Dimensions, usz Count);
f32 CalculateMaxSize(flex_dimension *Dimensions, usz Count);

layout_result Layout(ui_builder_result *Result, f32 Scale);

#endif // LAYOUT_HPP
