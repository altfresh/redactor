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
  UiBuilderResult result = {};
  result.elements = (UiBuilderElement *)malloc(sizeof(UiBuilderElement) * UI_BUILDER_ELEMENT_COUNT);
  result.strbuf = StrBuf::Create(1<<16);
  return result;
}

UiBuilderElement *AllocElement(UiBuilderResult *result)
{
  assert(result->element_count < UI_BUILDER_ELEMENT_COUNT);
  UiBuilderElement *Element = &result->elements[result->element_count++];
  return Mem::Zero(Element);
}

UiBuilderElement *EnterElement(UiBuilder *builder)
{
  UiBuilderElement *Element = AllocElement(&builder->result);
  if (builder->current != nullptr) {
    Element->parent = builder->current;
    // Child
    if (builder->current->child == nullptr) {
      builder->current->child = Element;
    } else {
      UiBuilderElement *Current = builder->current->child;
      while (Current->next != nullptr) {
        Current = Current->next;
      }
      Current->next = Element;
    }
  } else {
    builder->result.root = Element;
  }
  builder->current = Element;
  return Element;
}

void ExitElement(UiBuilder *builder)
{
  assert(builder->current != nullptr);
  builder->current = builder->current->parent;
}

UiBuilder UiBuilder::BeginRoot(FocusManager *focus, ResourcePack *res, F32 w, F32 h)
{
  UiBuilder builder = {};
  builder.result = AllocResultMalloc();
  builder.res = res;
  builder.focus = focus;
  UiBuilderElement *root = EnterElement(&builder);
  root->hash = Fnv64::HashInit();
  root->w = builder.DimPx(w);
  root->h = builder.DimPx(h);
  root->layout_type = UiLayoutType::ROW;
  return builder;
}

void UiBuilder::BeginRow()
{
  UiBuilderElement *element = EnterElement(this);
  element->layout_type = UiLayoutType::ROW;
}

void UiBuilder::BeginColumn()
{
  UiBuilderElement *element = EnterElement(this);
  element->layout_type = UiLayoutType::COLUMN;
}

void UiBuilder::BeginTable(UZ columns, UZ rows)
{
  UiBuilderElement *element = EnterElement(this);
  element->layout_type = UiLayoutType::TABLE;
  element->columns = columns;
  element->rows = rows;
}

void UiBuilder::BeginScreen()
{
  UiBuilderElement *element = EnterElement(this);
  element->layout_type = UiLayoutType::SCREEN;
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

void UiBuilder::SetDims(UiDimension w, UiDimension h)
{
  assert(current != nullptr);
  current->w = w;
  current->h = h;
}

void UiBuilder::SetPadding(F32 x, F32 y)
{
  assert(current != nullptr);
  current->padding_x = x;
  current->padding_y = y;
}

void UiBuilder::SetAlign(F32 x, F32 y)
{
  assert(current != nullptr);
  current->align_x = x;
  current->align_y = y;
}

void UiBuilder::SetID(ConstCStr id)
{
  assert(current != nullptr);
  current->id = result.strbuf.AddCstr(id);
  if (current->parent != nullptr) {
    if (current->parent->hash == 0) {
      current->hash = Fnv64::HashStr(Fnv64::HashInit(), current->id);
    } else {
      current->hash = Fnv64::HashStr(current->parent->hash, current->id);
    }
  } else {
    assert(false && "Don't set ID on root element");
  }
}

void UiBuilder::SetBorder(Rgba color_top, Rgba color_bottom, Rgba color_left, Rgba color_right)
{
  assert(current != nullptr);
  current->color_top = color_top;
  current->color_bottom = color_bottom;
  current->color_left = color_left;
  current->color_right = color_right;
}

void UiBuilder::SetBorder(Rgba color)
{
  SetBorder(color, color, color, color);
}

void UiBuilder::SetColor(Rgba color)
{
  assert(current != nullptr);
  current->color = color;
}

void UiBuilder::SetClip(bool clip)
{
  assert(current != nullptr);
  current->clip = clip;
}

bool UiBuilder::IsHovered()
{
  return focus->IsHovered(current->hash);
}

bool UiBuilder::IsFocused()
{
  return focus->IsFocused(current->hash);
}

bool UiBuilder::IsClicked()
{
  return focus->IsClicked(current->hash);
}

bool UiBuilder::IsPressed()
{
  return focus->IsPressed(current->hash);
}

UiDimension UiBuilder::DimPx(F32 value)
{
  UiDimension dimension = {};
  dimension.Type = UiDimension::type::PX;
  dimension.Value = value;
  return dimension;
}

UiDimension UiBuilder::DimProp(F32 value)
{
  UiDimension dimension = {};
  dimension.Type = UiDimension::type::PROPORTION;
  dimension.Value = value;
  return dimension;
}

UiDimension UiBuilder::DimAuto()
{
  UiDimension dimension = {};
  dimension.Type = UiDimension::type::AUTO;
  return dimension;
}

UiBuilderElement *PlaceMedia(UiBuilder *builder, UiMediaType media_type, ConstCStr resource, F32 w, F32 h)
{
  builder->BeginRow();
  UiBuilderElement *element = builder->current;
  builder->SetDims(builder->DimPx(w), builder->DimPx(h));
  element->resource = Str::FromCStr(resource);
  element->media_type = media_type;
  builder->End();
  return element;
}

void UiBuilder::MediaImage(ConstCStr resource, F32 size, Rgba color)
{
  ResourceImage *image = res->GetImage(Str::FromCStr(resource));
  assert(image != nullptr);

  F32 w = 0;
  F32 h = 0;
  if (image->trim) {
    w = image->clip_rect.w;
    h = image->clip_rect.h;
  } else {
    SDL_GetTextureSize(image->texture, &w, &h);
  }

  F32 tw = size;
  F32 th = h / w * size;

  UiBuilderElement *element = PlaceMedia(this, UiMediaType::IMAGE, resource, tw, th);
  element->color = color;
}

void UiBuilder::MediaText(ConstCStr resource, ConstCStr text, Rgba color)
{
  TTF_Font *font = res->GetFont(Str::FromCStr(resource));
  assert(font != nullptr);

  int w;
  TTF_MeasureString(font, text, 0, 0, &w, nullptr);
  UiBuilderElement *element = PlaceMedia(this, UiMediaType::TEXT, resource, w, TTF_GetFontHeight(font));
  element->color = color;
  element->text = result.strbuf.AddCstr(text);
}

UiBuilderResult UiBuilder::Leak()
{
  if (current != nullptr) {
    assert(false && "Unclosed element somewhere");
  }

  return result;
}

void PrintElement(UiBuilderElement *element, int indent)
{
  if (element == nullptr) {
    return;
  }

  for (int i = 0; i < indent; i++) {
    printf("  ");
  }

  switch (element->layout_type) {
  case UiLayoutType::ROW:
    printf("Row");
    break;
  case UiLayoutType::COLUMN:
    printf("Column");
    break;
  case UiLayoutType::SCREEN:
    printf("Screen");
    break;
  case UiLayoutType::TABLE:
    printf("Table %zux%zu", element->columns, element->rows);
    break;
  }

  if (element->id.data != nullptr) {
    printf(" (%.*s)", (int)element->id.size, element->id.data);
  }
  printf("\n");

  UiBuilderElement *current = element->child;
  while (current != nullptr) {
    PrintElement(current, indent + 1);
    current = current->next;
  }
}

void UiBuilder::Free()
{
  result.strbuf.Destroy();
  free(result.elements);
}
