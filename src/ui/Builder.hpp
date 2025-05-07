#ifndef BUILDER_HPP
#define BUILDER_HPP

#include "Basics/Defines.hpp"

struct ui_dimension
{
    enum class type
    {
        Px, Proportion, Auto
    };

    type Type;
    f32 Value;
};

enum class ui_layout_type
{
    Row, Column, Table
};

struct ui_builder_element
{
    ui_layout_type LayoutType;
    usz Columns;
    usz Rows;
    ui_dimension W;
    ui_dimension H;
    str ID;
    ui_builder_element *Parent;
    ui_builder_element *Child;
    ui_builder_element *Next;
};

struct ui_builder_result
{
    ui_builder_element *Root;
    ui_builder_element *Elements;
    usz ElementCount;
    uint8_t *StringBuffer;
    usz StringBufferSize;
};

struct ui_builder
{
    ui_builder_result Result;
    ui_builder_element *Current;

    // Element creation
    static ui_builder BeginRoot(f32 Width, f32 Height);
    void BeginRow();
    void BeginColumn();
    void BeginTable(usz Columns, usz Rows);
    void End();

    // Element properties
    void SetDims(ui_dimension W, ui_dimension H);
    void SetID(const_cstr ID);

    // Dimension generators
    ui_dimension DimPx(f32 Value);
    ui_dimension DimProp(f32 Value);
    ui_dimension DimAuto();

    // When you're done use this, free the root element yourself
    ui_builder_result Leak();
};

void PrintElement(ui_builder_element *Element, int Indent = 0);

#endif // BUILDER_HPP