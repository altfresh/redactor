#ifndef BUILDER_HPP
#define BUILDER_HPP

#include "Basics/Defines.hpp"
#include "Basics/StrBuf.hpp"
#include "Gfx/ResourcePack.hpp"
#include "UI/Focus.hpp"
struct UiDimension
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

enum class UiLayoutType
{
    Row, Column, Table, Screen
};

enum class UiMediaType
{
    None,
    Text,
    Image
};

struct UiBuilderElement
{
    UiLayoutType LayoutType;
    UZ Columns;
    UZ Rows;
    UiDimension W;
    UiDimension H;
    UiBuilderElement *Parent;
    UiBuilderElement *Child;
    UiBuilderElement *Next;
    F32 PaddingX;
    F32 PaddingY;
    F32 AlignX;
    F32 AlignY;
    bool Clip;

    Rgba Color;

    // TODO: For borders, doesn't look very nice though
    Rgba ColorTop;
    Rgba ColorBottom;
    Rgba ColorLeft;
    Rgba ColorRight;

    UiMediaType MediaType;
    F32 MediaSize;
    Str ID;
    Str Resource;
    Str Text;

    U64 Hash;
};

struct UiBuilderResult
{
    UiBuilderElement *root;
    UiBuilderElement *elements;
    UZ element_count;
    StrBuf strbuf;
};

struct UiBuilder
{
    ResourcePack *res;
    FocusManager *focus;
    UiBuilderResult result;
    UiBuilderElement *current;

    // Element creation
    static UiBuilder BeginRoot(FocusManager *Focus, ResourcePack *Res, F32 Width, F32 Height);
    void BeginRow();
    void BeginColumn();
    void BeginTable(UZ Columns, UZ Rows);
    void BeginScreen();
    void End();

    // One offs
    void Spring(F32 Power);

    // Element properties
    void SetPadding(F32 X, F32 Y);
    void SetDims(UiDimension W, UiDimension H);
    void SetAlign(F32 X, F32 Y);
    void SetID(ConstCStr ID);
    void SetBorder(Rgba ColorTop, Rgba ColorBottom, Rgba ColorLeft, Rgba ColorRight);
    void SetBorder(Rgba Color);
    void SetColor(Rgba Color);
    void SetClip(bool Clip);

    // Focus
    bool IsHovered();
    bool IsFocused();
    bool IsClicked();
    bool IsPressed();

    // Dimension generators
    UiDimension DimPx(F32 Value);
    UiDimension DimProp(F32 Value);
    UiDimension DimAuto();

    void MediaImage(ConstCStr Resource, F32 Size, Rgba Color = 0xFFFFFFFF);
    void MediaText(ConstCStr Resource, ConstCStr Text, Rgba Color);

    UiBuilderResult Leak();

    void Free();
};

void PrintElement(UiBuilderElement *Element, int Indent = 0);

#endif // BUILDER_HPP