#include "Builder.hpp"
#include "Basics/Defines.hpp"
#include "Basics/Fnv64.hpp"
#include "Doctor/Doctor.hpp"
#include <assert.h>
#include <stdio.h>

// TODO: Arena/Table allocator.
#define UI_BUILDER_ELEMENT_COUNT 4096
#define UI_BUILDER_STRING_BUFFER_SIZE (1<<16)

UiBuilderResult AllocResultMalloc()
{
    UiBuilderResult Result = {};
    Result.Elements = (ui_builder_element *)malloc(sizeof(ui_builder_element) * UI_BUILDER_ELEMENT_COUNT);
    Result.StrBuf = StrBuf::Create(1<<16);
    return Result;
}

ui_builder_element *AllocElement(UiBuilderResult *Result)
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

ui_builder ui_builder::BeginRoot(FocusManager *Focus, ResourcePack *Res, F32 W, F32 H)
{
    ui_builder Builder = {};
    Builder.Result = AllocResultMalloc();
    Builder.Res = Res;
    Builder.Focus = Focus;
    ui_builder_element *Root = EnterElement(&Builder);
    Root->Hash = Fnv64::HashInit();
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

void ui_builder::BeginTable(UZ Columns, UZ Rows)
{
    ui_builder_element *Element = EnterElement(this);
    Element->LayoutType = ui_layout_type::Table;
    Element->Columns = Columns;
    Element->Rows = Rows;
}

void ui_builder::BeginScreen()
{
    ui_builder_element *Element = EnterElement(this);
    Element->LayoutType = ui_layout_type::Screen;
}

void ui_builder::End()
{
    ExitElement(this);
}

void ui_builder::Spring(F32 Power)
{
    BeginRow();
    SetDims(DimProp(Power), DimProp(Power));
    End();
}

void ui_builder::SetDims(UiDimension W, UiDimension H)
{
    assert(Current != nullptr);
    Current->W = W;
    Current->H = H;
}

void ui_builder::SetPadding(F32 X, F32 Y)
{
    assert(Current != nullptr);
    Current->PaddingX = X;
    Current->PaddingY = Y;
}

void ui_builder::SetAlign(F32 X, F32 Y)
{
    assert(Current != nullptr);
    Current->AlignX = X;
    Current->AlignY = Y;
}

void ui_builder::SetID(ConstCStr ID)
{
    assert(Current != nullptr);
    Current->ID = Result.StrBuf.AddCstr(ID);
    if (Current->Parent != nullptr)
    {
        if (Current->Parent->Hash == 0)
        {
            Current->Hash = Fnv64::HashStr(Fnv64::HashInit(), Current->ID);
        }
        else
        {
            Current->Hash = Fnv64::HashStr(Current->Parent->Hash, Current->ID);
        }
    }
    else
    {
        assert(false && "Don't set ID on root element");
    }
}

void ui_builder::SetBorder(rgba ColorTop, rgba ColorBottom, rgba ColorLeft, rgba ColorRight)
{
    assert(Current != nullptr);
    Current->ColorTop = ColorTop;
    Current->ColorBottom = ColorBottom;
    Current->ColorLeft = ColorLeft;
    Current->ColorRight = ColorRight;
}

void ui_builder::SetBorder(rgba Color)
{
    SetBorder(Color, Color, Color, Color);
}   

void ui_builder::SetColor(rgba Color)
{
    assert(Current != nullptr);
    Current->Color = Color;
}

void ui_builder::SetClip(bool Clip)
{
    assert(Current != nullptr);
    Current->Clip = Clip;
}

bool ui_builder::IsHovered()
{
    return Focus->IsHovered(Current->Hash);
}

bool ui_builder::IsFocused()
{
    return Focus->IsFocused(Current->Hash);
}

bool ui_builder::IsClicked()
{
    return Focus->IsClicked(Current->Hash);
}

bool ui_builder::IsPressed()
{
    return Focus->IsPressed(Current->Hash);
}

UiDimension ui_builder::DimPx(F32 Value)
{
    UiDimension Dimension = {};
    Dimension.Type = UiDimension::type::Px;
    Dimension.Value = Value;
    return Dimension;
}

UiDimension ui_builder::DimProp(F32 Value)
{
    UiDimension Dimension = {};
    Dimension.Type = UiDimension::type::Proportion;
    Dimension.Value = Value;
    return Dimension;
}

UiDimension ui_builder::DimAuto()
{
    UiDimension Dimension = {};
    Dimension.Type = UiDimension::type::Auto;
    return Dimension;
}

ui_builder_element *PlaceMedia(ui_builder *Builder, ui_media_type MediaType, ConstCStr Resource, F32 W, F32 H)
{
    Builder->BeginRow();
    ui_builder_element *Element = Builder->Current;
    Builder->SetDims(Builder->DimPx(W), Builder->DimPx(H));
    Element->Resource = Str::FromCStr(Resource);
    Element->MediaType = MediaType;
    Builder->End();
    return Element;
}

void ui_builder::MediaImage(ConstCStr Resource, F32 Size, rgba Color)
{
    ResourceImage *Image = Res->GetImage(Str::FromCStr(Resource));
    assert(Image != nullptr);

    F32 W = 0;
    F32 H = 0;
    if (Image->trim)
    {
        W = Image->clip_rect.w;
        H = Image->clip_rect.h;
    }
    else
    {
        SDL_GetTextureSize(Image->texture, &W, &H);
    }

    F32 Tw = Size;
    F32 Th = H / W * Size;

    ui_builder_element *Element = PlaceMedia(this, ui_media_type::Image, Resource, Tw, Th);
    Element->Color = Color;
}

void ui_builder::MediaText(ConstCStr Resource, ConstCStr Text, rgba Color)
{
    TTF_Font *Font = Res->GetFont(Str::FromCStr(Resource));
    assert(Font != nullptr);

    int W;
    TTF_MeasureString(Font, Text, 0, 0, &W, nullptr);
    ui_builder_element *Element = PlaceMedia(this, ui_media_type::Text, Resource, W, TTF_GetFontHeight(Font));
    Element->Color = Color;
    Element->Text = Result.StrBuf.AddCstr(Text);
}

UiBuilderResult ui_builder::Leak()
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
        case ui_layout_type::Screen:
            printf("Screen");
            break;
        case ui_layout_type::Table:
            printf("Table %zux%zu", Element->Columns, Element->Rows);
            break;
    }

    if (Element->ID.data != nullptr)
    {
        printf(" (%.*s)", (int)Element->ID.size, Element->ID.data);
    }
    printf("\n");

    ui_builder_element *Current = Element->Child;
    while (Current != nullptr)
    {
        PrintElement(Current, Indent + 1);
        Current = Current->Next;
    }
}

void ui_builder::Free()
{
    Result.StrBuf.Destroy();
    free(Result.Elements);
}
