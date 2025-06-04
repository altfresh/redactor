#ifndef LAYOUT_HPP
#define LAYOUT_HPP

#include "Basics/Defines.hpp"
#include "UI/Builder.hpp"

#define LAYOUT_DIMENSION_MAX 1e10f
#define LAYOUT_DIMENSION_MIN -1e10f

struct flex_dimension
{
    F32 Proportion;
    F32 Size;
    F32 MinSize;
    F32 MaxSize;
};

struct layout_table_test
{
    vector2d *Table;
    UZ Width;
    UZ Height;
    UZ Index;

    void Create(UZ Width, UZ Height);
    // returns the index of the new element
    UZ Put(vector2d Size);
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
    UZ Count;
};

void FitProportionsToSize(flex_dimension *Dimensions, UZ Count, F32 Size);
void FitSizesToMinMax(flex_dimension *Dimensions, UZ Count);
void FitLayoutDimensions(flex_dimension *Dimensions, UZ Count, F32 Size);
F32 CalculateAutoSize(flex_dimension *Dimensions, UZ Count);
F32 CalculateMaxSize(flex_dimension *Dimensions, UZ Count);

layout_result Layout(ui_builder_result *Result, F32 Scale);

#endif // LAYOUT_HPP
