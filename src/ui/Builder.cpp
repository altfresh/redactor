#include "Builder.hpp"
#include <assert.h>
#include <stdio.h>

// TODO: Arena/Table allocator.
#define UI_BUILDER_ELEMENT_COUNT 1024
#define UI_BUILDER_STRING_BUFFER_SIZE (1<<16)

ui_builder_result AllocResultMalloc()
{
    ui_builder_result Result = {};
    Result.Elements = (ui_builder_element *)malloc(sizeof(ui_builder_element) * UI_BUILDER_ELEMENT_COUNT);
    Result.ElementCount = 0;
    Result.StringBuffer = (uint8_t *)malloc(UI_BUILDER_STRING_BUFFER_SIZE);
    Result.StringBufferSize = 0;
    return Result;
}

str AllocString(ui_builder_result *Result, str Str)
{
    assert(Result->StringBufferSize + Str.Size < UI_BUILDER_STRING_BUFFER_SIZE);
    memcpy(Result->StringBuffer + Result->StringBufferSize, Str.Data, Str.Size);
    str ResultStr = {};
    ResultStr.Data = Result->StringBuffer + Result->StringBufferSize;
    ResultStr.Size = Str.Size;
    Result->StringBufferSize += Str.Size;
    return ResultStr;
}

ui_builder_element *AllocElement(ui_builder_result *Result)
{
    assert(Result->ElementCount < UI_BUILDER_ELEMENT_COUNT);
    ui_builder_element *Element = &Result->Elements[Result->ElementCount++];
    return Mem::Zero(Element);
}

ui_builder_element *EnterElement(ui_builder *Builder)
{
    ui_builder_element *Element = AllocElement(&Builder->Result);
    if (Builder->Current != nullptr)
    {
        Element->Parent = Builder->Current;
        // Child
        if (Builder->Current->Child == nullptr)
        {
            Builder->Current->Child = Element;
        }
        else 
        {
            ui_builder_element *Current = Builder->Current->Child;
            while (Current->Next != nullptr)
            {
                Current = Current->Next;
            }
            Current->Next = Element;
        }
    }
    else 
    {
        Builder->Result.Root = Element;
    }
    Builder->Current = Element;
    return Element;
}

void ExitElement(ui_builder *Builder)
{
    assert(Builder->Current != nullptr);
    Builder->Current = Builder->Current->Parent;
}

ui_builder ui_builder::BeginRoot(f32 W, f32 H)
{
    ui_builder Builder = {};
    Builder.Result = AllocResultMalloc();
    ui_builder_element *Root = EnterElement(&Builder);
    Root->W = Builder.DimPx(W);
    Root->H = Builder.DimPx(H);
    Root->LayoutType = ui_layout_type::Row;
    return Builder;
}

void ui_builder::BeginRow()
{
    ui_builder_element *Element = EnterElement(this);
    Element->LayoutType = ui_layout_type::Row;
}

void ui_builder::BeginColumn()
{
    ui_builder_element *Element = EnterElement(this);
    Element->LayoutType = ui_layout_type::Column;
}

void ui_builder::BeginTable(usz Columns, usz Rows)
{
    ui_builder_element *Element = EnterElement(this);
    Element->LayoutType = ui_layout_type::Table;
    Element->Columns = Columns;
    Element->Rows = Rows;
}

void ui_builder::End()
{
    ExitElement(this);
}

void ui_builder::SetDims(ui_dimension W, ui_dimension H)
{
    assert(Current != nullptr);
    Current->W = W;
    Current->H = H;
}

void ui_builder::SetID(const_cstr ID)
{
    assert(Current != nullptr);
    Current->ID = AllocString(&Result, str::FromCStr(ID));
}

ui_dimension ui_builder::DimPx(f32 Value)
{
    ui_dimension Dimension = {};
    Dimension.Type = ui_dimension::type::Px;
    Dimension.Value = Value;
    return Dimension;
}

ui_dimension ui_builder::DimProp(f32 Value)
{
    ui_dimension Dimension = {};
    Dimension.Type = ui_dimension::type::Proportion;
    Dimension.Value = Value;
    return Dimension;
}

ui_dimension ui_builder::DimAuto()
{
    ui_dimension Dimension = {};
    Dimension.Type = ui_dimension::type::Auto;
    return Dimension;
}

ui_builder_result ui_builder::Leak()
{
    if (Current != nullptr)
    {
        assert(false && "Unclosed element somewhere");
    }

    return Result;
}

void PrintElement(ui_builder_element *Element, int Indent)
{
    if (Element == nullptr)
    {
        return;
    }

    for (int i = 0; i < Indent; i++)
    {
        printf("  ");
    }

    switch (Element->LayoutType)
    {
        case ui_layout_type::Row:
            printf("Row");
            break;
        case ui_layout_type::Column:
            printf("Column");
            break;
        case ui_layout_type::Table:
            printf("Table %zux%zu", Element->Columns, Element->Rows);
            break;
    }

    if (Element->ID.Data != nullptr)
    {
        printf(" (%.*s)", (int)Element->ID.Size, Element->ID.Data);
    }
    printf("\n");

    ui_builder_element *Current = Element->Child;
    while (Current != nullptr)
    {
        PrintElement(Current, Indent + 1);
        Current = Current->Next;
    }
}
