#include "Basics/Defines.hpp"

#define LAYOUT_DIMENSION_MAX 1e10f
#define LAYOUT_DIMENSION_MIN -1e10f

struct layout_dimension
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

void FitProportionsToSize(layout_dimension *Dimensions, usz Count, f32 Size);
void FitSizesToMinMax(layout_dimension *Dimensions, usz Count);
void FitLayoutDimensions(layout_dimension *Dimensions, usz Count, f32 Size);
f32 CalculateAutoSize(layout_dimension *Dimensions, usz Count);
f32 CalculateMaxSize(layout_dimension *Dimensions, usz Count);
