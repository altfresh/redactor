#include <cassert>
#include <cstddef>
#include <cstdio>
#include "UI/Layout.hpp"
#include "Basics/Defines.hpp"
#include "UI/Builder.hpp"

void FitProportionsToSize(flex_dimension *Dimensions, usz Count, f32 Size)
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

void FitSizesToMinMax(flex_dimension *Dimensions, usz Count)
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

void FitLayoutDimensions(flex_dimension *Dimensions, usz Count, f32 Size)
{
    FitProportionsToSize(Dimensions, Count, Size);
    FitSizesToMinMax(Dimensions, Count);
    FitProportionsToSize(Dimensions, Count, Size);
}

f32 CalculateAutoSize(flex_dimension *Dimensions, usz Count)
{
    f32 TotalSizeTaken = 0;
    
    for (usz i = 0; i < Count; i++)
    {
        TotalSizeTaken += Dimensions[i].Size;
    }

    return TotalSizeTaken;
}

f32 CalculateMaxSize(flex_dimension *Dimensions, usz Count)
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
    flex_dimension *DimensionsX = (flex_dimension *)calloc(this->Width, sizeof(flex_dimension));
    flex_dimension *DimensionsY = (flex_dimension *)calloc(this->Height, sizeof(flex_dimension));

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

static layout_result_obj *_AddResultObj(layout_result *Result)
{
    return &Result->Results[Result->Count++];
}

usz ChildCount(ui_builder_element *Element)
{
    // TODO: Get rid of iteration here.
    usz Count = 0;

    for (ui_builder_element *Child = Element->Child; Child; Child = Child->Next)
    {
        Count++;
    }

    return Count;
}

void PrintFlexDimension(flex_dimension *Dimension)
{
    printf("Size: %f, MinSize: %f, MaxSize: %f, Proportion: %f\n", Dimension->Size, Dimension->MinSize, Dimension->MaxSize, Dimension->Proportion);
}

layout_result_obj *LayoutCalcAutoSize(layout_result *Result, ui_builder_element *Element)
{
    flex_dimension_2d MyDimensions = { 0 };
    MyDimensions.X.MaxSize = LAYOUT_DIMENSION_MAX;
    MyDimensions.Y.MaxSize = LAYOUT_DIMENSION_MAX;

    if (Element->W.Type == ui_dimension::type::Px)
    {
        f32 Width = Element->W.Value;
        MyDimensions.X.MinSize = Width;
        MyDimensions.X.MaxSize = Width;
        MyDimensions.X.Size = Width;
    }
    if (Element->H.Type == ui_dimension::type::Px)
    {
        f32 Height = Element->H.Value;
        MyDimensions.Y.MinSize = Height;
        MyDimensions.Y.MaxSize = Height;
        MyDimensions.Y.Size = Height;
    }

    if (Element->W.Type == ui_dimension::type::Proportion)
    {
        MyDimensions.X.Proportion = Element->W.Value;
    }
    if (Element->H.Type == ui_dimension::type::Proportion)
    {
        MyDimensions.Y.Proportion = Element->H.Value;
    }

    layout_result_obj *Obj = _AddResultObj(Result);
    layout_result_obj *Current = nullptr;
    for (ui_builder_element *Child = Element->Child; Child; Child = Child->Next)
    {
        layout_result_obj *ChildResult = LayoutCalcAutoSize(Result, Child);
        if (Current == nullptr)
        {
            Obj->Child = ChildResult;
            Current = ChildResult;
        }
        else
        {
            Current->Next = ChildResult;
            Current = ChildResult;
        }

        switch (Element->LayoutType)
        {
        case ui_layout_type::Row:
            MyDimensions.X.Size += ChildResult->Size.X.Size;
            MyDimensions.Y.Size = Math::Max(ChildResult->Size.Y.Size, MyDimensions.Y.Size);
            break;
        case ui_layout_type::Column:
            MyDimensions.Y.Size += ChildResult->Size.Y.Size;
            MyDimensions.X.Size = Math::Max(ChildResult->Size.X.Size, MyDimensions.X.Size);
            break;
        case ui_layout_type::Screen:
            break;
        default:
            assert(false && "TODO!");
        }
    }

    MyDimensions.X.Size += Element->PaddingX * 2;
    MyDimensions.Y.Size += Element->PaddingY * 2;

    Obj->Element = Element;
    Obj->Size = MyDimensions;
    return Obj;
}

void LayoutFitProportions(layout_result_obj *Obj)
{
    flex_dimension *Dimensions = (flex_dimension *)calloc(ChildCount(Obj->Element), sizeof(flex_dimension));
    usz Index = 0;

    f32 InnerWidth = Obj->Size.X.Size - Obj->Element->PaddingX * 2;
    f32 InnerHeight = Obj->Size.Y.Size - Obj->Element->PaddingY * 2;

    switch (Obj->Element->LayoutType)
    {
    case ui_layout_type::Row:
        for (layout_result_obj *Child = Obj->Child; Child; Child = Child->Next)
        {
            FitLayoutDimensions(&Child->Size.Y, 1, InnerHeight);
            Dimensions[Index++] = Child->Size.X;
        }

        FitLayoutDimensions(Dimensions, Index, InnerWidth);

        Index = 0;
        for (layout_result_obj *Child = Obj->Child; Child; Child = Child->Next)
        {
            Child->Size.X = Dimensions[Index++];
            LayoutFitProportions(Child);
        }
        break;
    case ui_layout_type::Column:
        for (layout_result_obj *Child = Obj->Child; Child; Child = Child->Next)
        {
            FitLayoutDimensions(&Child->Size.X, 1, InnerWidth);
            Dimensions[Index++] = Child->Size.Y;
        }

        FitLayoutDimensions(Dimensions, Index, InnerHeight);

        Index = 0;
        for (layout_result_obj *Child = Obj->Child; Child; Child = Child->Next)
        {
            Child->Size.Y = Dimensions[Index++];
            LayoutFitProportions(Child);
        }
        break;
    case ui_layout_type::Screen:
        for (layout_result_obj *Child = Obj->Child; Child; Child = Child->Next)
        {
            FitLayoutDimensions(&Child->Size.X, 1, InnerWidth);
            FitLayoutDimensions(&Child->Size.Y, 1, InnerHeight);
            LayoutFitProportions(Child);
        }
        break;
    default:
        assert(false && "TODO!");
    }
    free(Dimensions);
}

void LayoutPosition(layout_result_obj *Obj, vector2d Offset)
{
    f32 InnerWidth = Obj->Size.X.Size - Obj->Element->PaddingX * 2;
    f32 InnerHeight = Obj->Size.Y.Size - Obj->Element->PaddingY * 2;

    f32 OffsetX = Offset.x + Obj->Element->PaddingX;
    f32 OffsetY = Offset.y + Obj->Element->PaddingY;

    for (layout_result_obj *Child = Obj->Child; Child; Child = Child->Next)
    {
        f32 AlignOffsX = (InnerWidth - Child->Size.X.Size) * Obj->Element->AlignX;
        f32 AlignOffsY = (InnerHeight - Child->Size.Y.Size) * Obj->Element->AlignY;

        switch (Obj->Element->LayoutType)
        {
        case ui_layout_type::Row:
            LayoutPosition(Child, {OffsetX + AlignOffsX, OffsetY + AlignOffsY});
            OffsetX += Child->Size.X.Size;
            break;
        case ui_layout_type::Column:
            LayoutPosition(Child, {OffsetX + AlignOffsX, OffsetY + AlignOffsY});
            OffsetY += Child->Size.Y.Size;
            break;
        case ui_layout_type::Screen:
            LayoutPosition(Child, {OffsetX + AlignOffsX, OffsetY + AlignOffsY});
            break;
        default:
            assert(false && "TODO!");
        }
    }
    
    Obj->Rect = {Offset.x, Offset.y, Obj->Size.X.Size, Obj->Size.Y.Size};
}

void LayoutScale(layout_result_obj *Obj, f32 Scale)
{
    Obj->Rect.x *= Scale;
    Obj->Rect.y *= Scale;
    Obj->Rect.w *= Scale;
    Obj->Rect.h *= Scale;
    for (layout_result_obj *Child = Obj->Child; Child; Child = Child->Next)
    {
        LayoutScale(Child, Scale);
    }
}

layout_result Layout(ui_builder_result *BuilderResult, f32 Scale)
{
    layout_result Result = {};
    Result.Results = (layout_result_obj *)calloc(BuilderResult->ElementCount, sizeof(layout_result_obj));
    layout_result_obj *Root = LayoutCalcAutoSize(&Result, BuilderResult->Root);
    Root->Size.X.Size = Root->Size.X.MinSize;
    Root->Size.Y.Size = Root->Size.Y.MinSize;
    LayoutFitProportions(Root);
    LayoutPosition(Root, {0, 0});
    LayoutScale(Root, Scale);


    return Result;
}
