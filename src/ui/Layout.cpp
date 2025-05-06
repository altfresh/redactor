#include <cassert>
#include "UI/Layout.hpp"
#include "Basics/Defines.hpp"

void FitProportionsToSize(layout_dimension *Dimensions, usz Count, f32 Size)
{
    f32 TotalSizeTaken = 0;
    f32 TotalProportion = 0;
    for (usz i = 0; i < Count; i++)
    {
        TotalSizeTaken += Dimensions[i].Size;
        TotalProportion += Dimensions[i].Proportion;
    }

    if (TotalProportion == 0.0f)
    {
        TotalProportion = 1.0f;
    }

    f32 FittingSize = Size - TotalSizeTaken;
    for (usz i = 0; i < Count; i++)
    {
        Dimensions[i].Size += (Dimensions[i].Proportion / TotalProportion) * FittingSize;
        TotalSizeTaken += Dimensions[i].Size;
    }
}

void FitSizesToMinMax(layout_dimension *Dimensions, usz Count)
{
    for (usz i = 0; i < Count; i++)
    {
        if (Dimensions[i].Size < Dimensions[i].MinSize) 
        {
            Dimensions[i].Size = Dimensions[i].MinSize;
            Dimensions[i].Proportion = 0.0f; // Final size is decided!
        }
        else if (Dimensions[i].Size > Dimensions[i].MaxSize)
        {
            Dimensions[i].Size = Dimensions[i].MaxSize;
            Dimensions[i].Proportion = 0.0f; // Final size is decided!
        }
    }
}

void FitLayoutDimensions(layout_dimension *Dimensions, usz Count, f32 Size)
{
    FitProportionsToSize(Dimensions, Count, Size);
    FitSizesToMinMax(Dimensions, Count);
    FitProportionsToSize(Dimensions, Count, Size);
}

f32 CalculateAutoSize(layout_dimension *Dimensions, usz Count)
{
    f32 TotalSizeTaken = 0;
    
    for (usz i = 0; i < Count; i++)
    {
        TotalSizeTaken += Dimensions[i].Size;
    }

    return TotalSizeTaken;
}

f32 CalculateMaxSize(layout_dimension *Dimensions, usz Count)
{
    f32 MaxSize = LAYOUT_DIMENSION_MIN;
    for (usz i = 0; i < Count; i++)
    {
        if (Dimensions[i].Size > MaxSize)
        {
            MaxSize = Dimensions[i].Size;
        }
    }

    return MaxSize;
}

void layout_table_test::Create(usz Width, usz Height)
{
    this->Width = Width;
    this->Height = Height;
    this->Table = (vector2d *)calloc(Width * Height, sizeof(vector2d));
}

usz layout_table_test::Put(vector2d Size)
{
    usz Index = this->Index++; 
    this->Table[Index] = Size;
    return Index;
}

rect *layout_table_test::GetRects()
{
    if (this->Index < this->Width * this->Height)
    {
        assert(false && "Not enough elements in the table");
    }

    rect *Rects = (rect *)calloc(this->Index, sizeof(rect));
    layout_dimension *DimensionsX = (layout_dimension *)calloc(this->Width, sizeof(layout_dimension));
    layout_dimension *DimensionsY = (layout_dimension *)calloc(this->Height, sizeof(layout_dimension));

    for (usz i = 0; i < this->Height; i++)
    {
        for (usz j = 0; j < this->Width; j++)
        {
            DimensionsX[j].MinSize = Math::Max(DimensionsX[j].MinSize, this->Table[i * this->Width + j].x);
        }
    }

    for (usz i = 0; i < this->Width; i++)
    {
        for (usz j = 0; j < this->Height; j++)
        {
            DimensionsY[j].MinSize = Math::Max(DimensionsY[j].MinSize, this->Table[j * this->Width + i].y);
        }
    }

    FitLayoutDimensions(DimensionsX, this->Width, CalculateAutoSize(DimensionsX, this->Width));
    FitLayoutDimensions(DimensionsY, this->Height, CalculateAutoSize(DimensionsY, this->Height));

    f32 X = 0;
    for (usz i = 0; i < this->Width; i++)
    {
        f32 Y = 0;
        for (usz j = 0; j < this->Height; j++)
        {
            Rects[j * this->Width + i] = {X, Y, DimensionsX[i].Size, DimensionsY[j].Size};
            Y += DimensionsY[j].Size;
        }
        X += DimensionsX[i].Size;
    }

    free(DimensionsX);
    free(DimensionsY);

    return Rects;
}

void layout_table_test::Destroy()
{
    free(this->Table);
}