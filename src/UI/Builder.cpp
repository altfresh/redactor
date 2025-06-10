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
    Result.elements = (UiBuilderElement *)malloc(sizeof(UiBuilderElement) * UI_BUILDER_ELEMENT_COUNT);
    Result.strbuf = StrBuf::Create(1<<16);
    return Result;
}

UiBuilderElement *AllocElement(UiBuilderResult *Result)
{
    assert(Result->element_count < UI_BUILDER_ELEMENT_COUNT);
    UiBuilderElement *Element = &Result->elements[Result->element_count++];
    return Mem::Zero(Element);
}

UiBuilderElement *EnterElement(UiBuilder *Builder)
{
    UiBuilderElement *Element = AllocElement(&Builder->result);
    if (Builder->current != nullptr)
    {
        Element->Parent = Builder->current;
        // Child
        if (Builder->current->Child == nullptr)
        {
            Builder->current->Child = Element;
        }
        else 
        {
            UiBuilderElement *Current = Builder->current->Child;
            while (Current->Next != nullptr)
            {
                Current = Current->Next;
            }
            Current->Next = Element;
        }
    }
    else 
    {
        Builder->result.root = Element;
    }
    Builder->current = Element;
    return Element;
}

void ExitElement(UiBuilder *Builder)
{
    assert(Builder->current != nullptr);
    Builder->current = Builder->current->Parent;
}

UiBuilder UiBuilder::BeginRoot(FocusManager *Focus, ResourcePack *Res, F32 W, F32 H)
{
    UiBuilder Builder = {};
    Builder.result = AllocResultMalloc();
    Builder.res = Res;
    Builder.focus = Focus;
    UiBuilderElement *Root = EnterElement(&Builder);
    Root->Hash = Fnv64::HashInit();
    Root->W = Builder.DimPx(W);
    Root->H = Builder.DimPx(H);
    Root->LayoutType = UiLayoutType::Row;
    return Builder;
}

void UiBuilder::BeginRow()
{
    UiBuilderElement *Element = EnterElement(this);
    Element->LayoutType = UiLayoutType::Row;
}

void UiBuilder::BeginColumn()
{
    UiBuilderElement *Element = EnterElement(this);
    Element->LayoutType = UiLayoutType::Column;
}

void UiBuilder::BeginTable(UZ Columns, UZ Rows)
{
    UiBuilderElement *Element = EnterElement(this);
    Element->LayoutType = UiLayoutType::Table;
    Element->Columns = Columns;
    Element->Rows = Rows;
}

void UiBuilder::BeginScreen()
{
    UiBuilderElement *Element = EnterElement(this);
    Element->LayoutType = UiLayoutType::Screen;
}

void UiBuilder::End()
{
    ExitElement(this);
}

void UiBuilder::Spring(F32 Power)
{
    BeginRow();
    SetDims(DimProp(Power), DimProp(Power));
    End();
}

void UiBuilder::SetDims(UiDimension W, UiDimension H)
{
    assert(current != nullptr);
    current->W = W;
    current->H = H;
}

void UiBuilder::SetPadding(F32 X, F32 Y)
{
    assert(current != nullptr);
    current->PaddingX = X;
    current->PaddingY = Y;
}

void UiBuilder::SetAlign(F32 X, F32 Y)
{
    assert(current != nullptr);
    current->AlignX = X;
    current->AlignY = Y;
}

void UiBuilder::SetID(ConstCStr ID)
{
    assert(current != nullptr);
    current->ID = result.strbuf.AddCstr(ID);
    if (current->Parent != nullptr)
    {
        if (current->Parent->Hash == 0)
        {
            current->Hash = Fnv64::HashStr(Fnv64::HashInit(), current->ID);
        }
        else
        {
            current->Hash = Fnv64::HashStr(current->Parent->Hash, current->ID);
        }
    }
    else
    {
        assert(false && "Don't set ID on root element");
    }
}

void UiBuilder::SetBorder(Rgba ColorTop, Rgba ColorBottom, Rgba ColorLeft, Rgba ColorRight)
{
    assert(current != nullptr);
    current->ColorTop = ColorTop;
    current->ColorBottom = ColorBottom;
    current->ColorLeft = ColorLeft;
    current->ColorRight = ColorRight;
}

void UiBuilder::SetBorder(Rgba Color)
{
    SetBorder(Color, Color, Color, Color);
}

void UiBuilder::SetColor(Rgba Color)
{
    assert(current != nullptr);
    current->Color = Color;
}

void UiBuilder::SetClip(bool Clip)
{
    assert(current != nullptr);
    current->Clip = Clip;
}

bool UiBuilder::IsHovered()
{
    return focus->IsHovered(current->Hash);
}

bool UiBuilder::IsFocused()
{
    return focus->IsFocused(current->Hash);
}

bool UiBuilder::IsClicked()
{
    return focus->IsClicked(current->Hash);
}

bool UiBuilder::IsPressed()
{
    return focus->IsPressed(current->Hash);
}

UiDimension UiBuilder::DimPx(F32 Value)
{
    UiDimension Dimension = {};
    Dimension.Type = UiDimension::type::Px;
    Dimension.Value = Value;
    return Dimension;
}

UiDimension UiBuilder::DimProp(F32 Value)
{
    UiDimension Dimension = {};
    Dimension.Type = UiDimension::type::Proportion;
    Dimension.Value = Value;
    return Dimension;
}

UiDimension UiBuilder::DimAuto()
{
    UiDimension Dimension = {};
    Dimension.Type = UiDimension::type::Auto;
    return Dimension;
}

UiBuilderElement *PlaceMedia(UiBuilder *Builder, UiMediaType MediaType, ConstCStr Resource, F32 W, F32 H)
{
    Builder->BeginRow();
    UiBuilderElement *Element = Builder->current;
    Builder->SetDims(Builder->DimPx(W), Builder->DimPx(H));
    Element->Resource = Str::FromCStr(Resource);
    Element->MediaType = MediaType;
    Builder->End();
    return Element;
}

void UiBuilder::MediaImage(ConstCStr Resource, F32 Size, Rgba Color)
{
    ResourceImage *Image = res->GetImage(Str::FromCStr(Resource));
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

    UiBuilderElement *Element = PlaceMedia(this, UiMediaType::Image, Resource, Tw, Th);
    Element->Color = Color;
}

void UiBuilder::MediaText(ConstCStr Resource, ConstCStr Text, Rgba Color)
{
    TTF_Font *Font = res->GetFont(Str::FromCStr(Resource));
    assert(Font != nullptr);

    int W;
    TTF_MeasureString(Font, Text, 0, 0, &W, nullptr);
    UiBuilderElement *Element = PlaceMedia(this, UiMediaType::Text, Resource, W, TTF_GetFontHeight(Font));
    Element->Color = Color;
    Element->Text = result.strbuf.AddCstr(Text);
}

UiBuilderResult UiBuilder::Leak()
{
    if (current != nullptr)
    {
        assert(false && "Unclosed element somewhere");
    }

    return result;
}

void PrintElement(UiBuilderElement *Element, int Indent)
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
        case UiLayoutType::Row:
            printf("Row");
            break;
        case UiLayoutType::Column:
            printf("Column");
            break;
        case UiLayoutType::Screen:
            printf("Screen");
            break;
        case UiLayoutType::Table:
            printf("Table %zux%zu", Element->Columns, Element->Rows);
            break;
    }

    if (Element->ID.data != nullptr)
    {
        printf(" (%.*s)", (int)Element->ID.size, Element->ID.data);
    }
    printf("\n");

    UiBuilderElement *Current = Element->Child;
    while (Current != nullptr)
    {
        PrintElement(Current, Indent + 1);
        Current = Current->Next;
    }
}

void UiBuilder::Free()
{
    result.strbuf.Destroy();
    free(result.elements);
}
