#ifndef BUILDER_HPP
#define BUILDER_HPP

#include "Basics/Defines.hpp"
#include "Basics/StrBuf.hpp"
#include "Gfx/ResourcePack.hpp"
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
    F32 Value;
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
    UZ Columns;
    UZ Rows;
    ui_dimension W;
    ui_dimension H;
    ui_builder_element *Parent;
    ui_builder_element *Child;
    ui_builder_element *Next;
    F32 PaddingX;
    F32 PaddingY;
    F32 AlignX;
    F32 AlignY;
    bool Clip;

    rgba Color;

    // TODO: For borders, doesn't look very nice though
    rgba ColorTop;
    rgba ColorBottom;
    rgba ColorLeft;
    rgba ColorRight;

    ui_media_type MediaType;
    F32 MediaSize;
    Str ID;
    Str Resource;
    Str Text;

    U64 Hash;
};

struct ui_builder_result
{
    ui_builder_element *Root;
    ui_builder_element *Elements;
    UZ ElementCount;
    StrBuf StrBuf;
};

struct ui_builder
{
    resource_pack *Res;
    focus_manager *Focus;
    ui_builder_result Result;
    ui_builder_element *Current;

    // Element creation
    static ui_builder BeginRoot(focus_manager *Focus, resource_pack *Res, F32 Width, F32 Height);
    void BeginRow();
    void BeginColumn();
    void BeginTable(UZ Columns, UZ Rows);
    void BeginScreen();
    void End();

    // One offs
    void Spring(F32 Power);

    // Element properties
    void SetPadding(F32 X, F32 Y);
    void SetDims(ui_dimension W, ui_dimension H);
    void SetAlign(F32 X, F32 Y);
    void SetID(ConstCStr ID);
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
    ui_dimension DimPx(F32 Value);
    ui_dimension DimProp(F32 Value);
    ui_dimension DimAuto();

    void MediaImage(ConstCStr Resource, F32 Size, rgba Color = 0xFFFFFFFF);
    void MediaText(ConstCStr Resource, ConstCStr Text, rgba Color);

    ui_builder_result Leak();

    void Free();
};

void PrintElement(ui_builder_element *Element, int Indent = 0);

#endif // BUILDER_HPP