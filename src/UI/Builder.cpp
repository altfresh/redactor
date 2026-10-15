#include "Builder.hpp"
#include "Basics/Mem.hpp"
#include "Basics/Fnv64.hpp"
#include "UI/Focus.hpp"
#include <assert.h>
#include <stdio.h>
#include <stdexcept>

#define UI_BUILDER_STRING_BUFFER_SIZE (1<<16)


UiBuilderResult AllocResultMalloc()
{
  UiBuilderResult result = {};
  result.chunks = Box<UiBuilderChunk>::Make();
  if (!result.chunks) throw std::runtime_error("UI Builder: malloc failed");
  result.strbuf = StrBuf::Create(UI_BUILDER_STRING_BUFFER_SIZE);
  return result;
}

UiBuilderElement *AllocElement(UiBuilderResult *result)
{
  UZ chunk_idx = result->element_count / UI_BUILDER_CHUNK_SIZE;
  UZ elem_idx = result->element_count % UI_BUILDER_CHUNK_SIZE;

  // We can optimize this by keeping track of the current chunk,
  // but since element_count only ever increases sequentially during Builder usage,
  // we can just traverse to the end or keep a pointer in UiBuilderResult.
  // Wait, traversing is fast enough for typical UI sizes, but let's just do it cleanly.
  UiBuilderChunk *curr = result->chunks.get();
  for (UZ i = 0; i < chunk_idx; i++) {
    if (!curr->next) {
      curr->next = Box<UiBuilderChunk>::Make();
      if (!curr->next) throw std::runtime_error("UI Builder: chunk malloc failed");
    }
    curr = curr->next.get();
  }

  UiBuilderElement *element = &curr->elements[elem_idx];
  result->element_count++;
  *element = {};
  return element;
}

UiBuilderElement *EnterElement(UiBuilder *builder)
{
  UiBuilderElement *element = AllocElement(&builder->result);
  if (builder->current != nullptr) {
    element->parent = builder->current;
    // Child
    if (builder->current->child == nullptr) {
      builder->current->child = element;
    } else {
      UiBuilderElement *Current = builder->current->child;
      while (Current->next != nullptr) {
        Current = Current->next;
      }
      Current->next = element;
    }
    builder->current->child_count++;
  } else {
    builder->result.root = element;
  }
  builder->current = element;
  return element;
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

void UiBuilder::Spring(F32 power)
{
  BeginRow();
  SetDims(DimProp(power), DimProp(power));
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

void UiBuilder::SetInteractive(bool interactive)
{
  assert(current != nullptr);
  this->focus->SetInteractive(current->hash, interactive);
}

void UiBuilder::SetID(IZ id)
{
  assert(current != nullptr);

  if (current->parent != nullptr) {
    if (current->parent->hash == 0) {
      current->hash = Fnv64::Hash(this->IdSeed(), id);
    } else {
      current->hash = Fnv64::Hash(current->parent->hash, id);
    }
  } else {
    assert(false && "Don't set ID on root element");
  }
}

void UiBuilder::SetID(std::string_view id)
{
  assert(current != nullptr);
  current->id = result.strbuf.AddStr(id);
  if (current->parent != nullptr) {
    if (current->parent->hash == 0) {
      current->hash = Fnv64::HashStr(this->IdSeed(), current->id);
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
  current->color_top = Th(color_top);
  current->color_bottom = Th(color_bottom);
  current->color_left = Th(color_left);
  current->color_right = Th(color_right);
}

void UiBuilder::SetBorder(Rgba color)
{
  SetBorder(color, color, color, color);
}

void UiBuilder::SetBorder(ExactColor color)
{
  assert(current != nullptr);
  current->color_top = current->color_bottom = current->color_left = current->color_right = color.rgba;
}

void UiBuilder::SetColor(Rgba color)
{
  SetColor(ExactColor{Th(color)});
}

void UiBuilder::SetColor(ExactColor color)
{
  assert(current != nullptr);
  current->color = color.rgba;
}

auto UiBuilder::SetOverflow(UiOverflow x, UiOverflow y) -> void
{
  assert(current != nullptr);
  if (y==UiOverflow::SCROLL) {
    this->focus->SetScrollDirection(this->current->hash, ScrollDirection::VERTICAL);
  }
  if (x==UiOverflow::SCROLL) {
    this->focus->SetScrollDirection(this->current->hash, ScrollDirection::HORIZONTAL);
  }
  current->overflow_x = x;
  current->overflow_y = y;
}

auto UiBuilder::IgnoreContentSize() -> void
{
  assert(current != nullptr);
  current->ignore_content_size = true;
}

auto UiBuilder::KeepScroll() -> void
{
  assert(current != nullptr);
  this->focus->GetOrCreate(this->current->hash).keep_scroll = true;
}

auto UiBuilder::HideScrollbar() -> void
{
  assert(current != nullptr);
  current->no_scrollbar = true;
}

auto UiBuilder::SetPointerCursor() -> void
{
  assert(current != nullptr);
  this->focus->SetPointerCursor(this->current->hash, true);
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

int UiBuilder::GetClicks()
{
  if (focus->IsClicked(current->hash)) {
    return focus->click_count;
  }
  return 0;
}

bool UiBuilder::IsPressed()
{
  return focus->IsPressed(current->hash);
}

UiDimension UiBuilder::DimPx(F32 value)
{
  UiDimension dimension = {};
  dimension.type = UiDimension::Type::PX;
  dimension.value = value;
  return dimension;
}

UiDimension UiBuilder::DimProp(F32 value)
{
  UiDimension dimension = {};
  dimension.type = UiDimension::Type::PROPORTION;
  dimension.value = value;
  return dimension;
}

UiDimension UiBuilder::DimAuto()
{
  UiDimension dimension = {};
  dimension.type = UiDimension::Type::AUTO;
  return dimension;
}

UiBuilderElement *PlaceMedia(UiBuilder *builder, UiMediaType media_type, std::string_view resource, F32 w, F32 h)
{
  builder->BeginRow();
  UiBuilderElement *element = builder->current;
  builder->SetDims(builder->DimPx(w), builder->DimPx(h));
  element->resource = builder->result.strbuf.AddStr(resource);
  element->media_type = media_type;
  builder->End();
  return element;
}

void UiBuilder::MediaImage(std::string_view resource, F32 size, Rgba color)
{
  MediaImage(resource, size, ExactColor{Th(color)});
}

void UiBuilder::MediaImage(std::string_view resource, F32 size, ExactColor color)
{
  ResourceImage *image = res->GetImage(resource);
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
  element->color = color.rgba;
}

void UiBuilder::MediaText(std::string_view resource, std::string_view text, Rgba color)
{
  MediaText(resource, text, ExactColor{Th(color)});
}

void UiBuilder::MediaText(std::string_view resource, std::string_view text, ExactColor color)
{
  TTF_Font *font = res->GetFont(resource);
  assert(font != nullptr);

  int w;
  TTF_MeasureString(font, text.data(), text.size(), 0, &w, nullptr);
  UiBuilderElement *element = PlaceMedia(this, UiMediaType::TEXT, resource, w, TTF_GetFontHeight(font));
  element->color = color.rgba;
  element->text = result.strbuf.AddStr(text);
}

UiBuilderResult UiBuilder::Leak()
{
  if (current != nullptr) {
    assert(false && "Unclosed element somewhere");
  }

  return std::move(result);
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

  if (element->id.size() != 0) {
    printf(" (%.*s)", (int)element->id.size(), element->id.data());
  }
  printf("\n");

  UiBuilderElement *current = element->child;
  while (current != nullptr) {
    PrintElement(current, indent + 1);
    current = current->next;
  }
}

auto UiBuilder::InsertGap(F32 w, F32 h) -> void
{
  BeginRow();
  SetDims({UiDimension::Type::PX, w}, {UiDimension::Type::PX, h});
  End();
}

void UiBuilder::Free()
{
  result.strbuf.Destroy();
  result.chunks = Box<UiBuilderChunk>();
}
