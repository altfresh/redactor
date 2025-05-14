#ifndef BUILDER_HPP
#define BUILDER_HPP

#include "Basics/Defines.hpp"
#include "Basics/StringBuf.hpp"
#include "Redactor/ResourcePack.hpp"
#include "UI/Focus.hpp"
struct ui_dimension
{
    enum class type
    {
        Auto,
        Px,
        Proportion
    };

    type Type;
    f32 Value;
};

enum class ui_layout_type
{
    Row, Column, Table, Screen
};

enum class ui_media_type
{
    None,
    Text,
    Image
};

struct ui_builder_element
{
    ui_layout_type LayoutType;
    usz Columns;
    usz Rows;
    ui_dimension W;
    ui_dimension H;
    ui_builder_element *Parent;
    ui_builder_element *Child;
    ui_builder_element *Next;
    f32 PaddingX;
    f32 PaddingY;
    f32 AlignX;
    f32 AlignY;
    bool Clip;

    rgba Color;

    // TODO: For borders, doesn't look very nice though
    rgba ColorTop;
    rgba ColorBottom;
    rgba ColorLeft;
    rgba ColorRight;

    ui_media_type MediaType;
    f32 MediaSize;
    str ID;
    str Resource;
    str Text;

    u64 Hash;
};

struct ui_builder_result
{
    ui_builder_element *Root;
    ui_builder_element *Elements;
    usz ElementCount;
    stringbuf StringBuf;
};

struct ui_builder
{
    resource_pack *Res;
    focus_manager *Focus;
    ui_builder_result Result;
    ui_builder_element *Current;

    // Element creation
    static ui_builder BeginRoot(focus_manager *Focus, resource_pack *Res, f32 Width, f32 Height);
    void BeginRow();
    void BeginColumn();
    void BeginTable(usz Columns, usz Rows);
    void BeginScreen();
    void End();

    // One offs
    void Spring(f32 Power);

    // Element properties
    void SetPadding(f32 X, f32 Y);
    void SetDims(ui_dimension W, ui_dimension H);
    void SetAlign(f32 X, f32 Y);
    void SetID(const_cstr ID);
    void SetBorder(rgba ColorTop, rgba ColorBottom, rgba ColorLeft, rgba ColorRight);
    void SetBorder(rgba Color);
    void SetColor(rgba Color);
    void SetClip(bool Clip);

    // Focus
    bool IsHovered();
    bool IsFocused();
    bool IsClicked();
    bool IsPressed();

    // Dimension generators
    ui_dimension DimPx(f32 Value);
    ui_dimension DimProp(f32 Value);
    ui_dimension DimAuto();

    void MediaImage(const_cstr Resource, f32 Size, rgba Color = 0xFFFFFFFF);
    void MediaText(const_cstr Resource, const_cstr Text, rgba Color);

    ui_builder_result Leak();

    void Free();
};

void PrintElement(ui_builder_element *Element, int Indent = 0);

#endif // BUILDER_HPP