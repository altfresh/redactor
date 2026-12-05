#include "Builder.hpp"
#include "Basics/Mem.hpp"
#include "Basics/Fnv64.hpp"
#include "UI/Focus.hpp"
#include <assert.h>
#include <stdio.h>
#include <stdexcept>

#define UI_BUILDER_STRING_BUFFER_SIZE (1<<16)


UiArena::~UiArena()
{
  Destroy();
}

UiArena::UiArena(UiArena &&other) noexcept
  : chunks(std::move(other.chunks)),
    current_chunk(other.current_chunk),
    current_chunk_idx(other.current_chunk_idx),
    strbuf(std::move(other.strbuf)),
    element_count(other.element_count)
{
  other.current_chunk = nullptr;
  other.current_chunk_idx = 0;
  other.element_count = 0;
}

UiArena &UiArena::operator=(UiArena &&other) noexcept
{
  if (this != &other) {
    Destroy();
    chunks = std::move(other.chunks);
    current_chunk = other.current_chunk;
    current_chunk_idx = other.current_chunk_idx;
    strbuf = std::move(other.strbuf);
    element_count = other.element_count;
    other.current_chunk = nullptr;
    other.current_chunk_idx = 0;
    other.element_count = 0;
  }
  return *this;
}

void UiArena::EnsureInitialized()
{
  if (!chunks) {
    chunks = Box<UiBuilderChunk>::Make();
    if (!chunks) throw std::runtime_error("UI Builder: chunk malloc failed");
    current_chunk = chunks.get();
    current_chunk_idx = 0;
  }
  if (strbuf.chunks.empty()) {
    strbuf = StrBuf::Create(UI_BUILDER_STRING_BUFFER_SIZE);
  }
}

void UiArena::Reset()
{
  element_count = 0;
  current_chunk = chunks.get();
  current_chunk_idx = 0;
  strbuf.Reset();
}

void UiArena::Destroy()
{
  element_count = 0;
  current_chunk = nullptr;
  current_chunk_idx = 0;
  strbuf.Destroy();
  chunks = Box<UiBuilderChunk>();
}

UiBuilderResult::UiBuilderResult(UiBuilderResult &&other) noexcept
  : root(other.root),
    element_count(other.element_count),
    res(other.res),
    markdown_docs(std::move(other.markdown_docs)),
    owned_arena(std::move(other.owned_arena)),
    arena(other.arena == &other.owned_arena ? nullptr : other.arena)
{
  if (arena == nullptr) {
    arena = &owned_arena;
  }
  other.root = nullptr;
  other.element_count = 0;
  other.arena = nullptr;
}

UiBuilderResult &UiBuilderResult::operator=(UiBuilderResult &&other) noexcept
{
  if (this != &other) {
    root = other.root;
    element_count = other.element_count;
    res = other.res;
    markdown_docs = std::move(other.markdown_docs);
    owned_arena = std::move(other.owned_arena);
    arena = (other.arena == &other.owned_arena) ? &owned_arena : other.arena;
    other.root = nullptr;
    other.element_count = 0;
    other.arena = nullptr;
  }
  return *this;
}

void UiBuilderResult::Free()
{
  if (arena == &owned_arena) {
    owned_arena.Destroy();
  }
}

UiBuilder::UiBuilder(UiBuilder &&other) noexcept
  : res(other.res),
    focus(other.focus),
    result(std::move(other.result)),
    arena(other.arena == &other.owned_arena ? nullptr : other.arena),
    owned_arena(std::move(other.owned_arena)),
    current(other.current),
    open_depth(other.open_depth),
    stray_ends(other.stray_ends),
    reopened_root(other.reopened_root),
    id_scope(other.id_scope),
    wrap_width(other.wrap_width),
    markdown_docs(std::move(other.markdown_docs))
{
  if (arena == nullptr) {
    arena = &owned_arena;
  }
  other.res = nullptr;
  other.focus = nullptr;
  other.arena = nullptr;
  other.current = nullptr;
}

UiBuilder &UiBuilder::operator=(UiBuilder &&other) noexcept
{
  if (this != &other) {
    res = other.res;
    focus = other.focus;
    result = std::move(other.result);
    owned_arena = std::move(other.owned_arena);
    arena = (other.arena == &other.owned_arena) ? &owned_arena : other.arena;
    current = other.current;
    open_depth = other.open_depth;
    stray_ends = other.stray_ends;
    reopened_root = other.reopened_root;
    id_scope = other.id_scope;
    wrap_width = other.wrap_width;
    markdown_docs = std::move(other.markdown_docs);
    other.res = nullptr;
    other.focus = nullptr;
    other.arena = nullptr;
    other.current = nullptr;
  }
  return *this;
}

UiBuilderElement *AllocElement(UiArena *arena)
{
  arena->EnsureInitialized();

  UZ chunk_idx = arena->element_count / UI_BUILDER_CHUNK_SIZE;
  UZ elem_idx = arena->element_count % UI_BUILDER_CHUNK_SIZE;

  if (arena->current_chunk == nullptr) {
    arena->current_chunk = arena->chunks.get();
    arena->current_chunk_idx = 0;
  }

  while (arena->current_chunk_idx < chunk_idx) {
    if (!arena->current_chunk->next) {
      arena->current_chunk->next = Box<UiBuilderChunk>::Make();
      if (!arena->current_chunk->next) throw std::runtime_error("UI Builder: chunk malloc failed");
    }
    arena->current_chunk = arena->current_chunk->next.get();
    arena->current_chunk_idx++;
  }

  UiBuilderElement *element = &arena->current_chunk->elements[elem_idx];
  arena->element_count++;
  *element = {};
  return element;
}

UiBuilderElement *EnterElement(UiBuilder *builder)
{
  if (builder->current == nullptr && builder->result.root != nullptr) {
    // The root was closed already: going on would replace it, losing all
    // that was built. Add to the root instead.
    builder->reopened_root++;
    builder->current = builder->result.root;
    builder->open_depth = 1;
  }
  builder->open_depth++;
  UiBuilderElement *element = AllocElement(builder->GetArena());
  if (builder->current != nullptr) {
    element->parent = builder->current;
    // Child
    if (builder->current->child == nullptr) {
      builder->current->child = element;
      builder->current->last_child = element;
    } else {
      if (builder->current->last_child != nullptr) {
        builder->current->last_child->next = element;
        builder->current->last_child = element;
      } else {
        UiBuilderElement *Current = builder->current->child;
        while (Current->next != nullptr) {
          Current = Current->next;
        }
        Current->next = element;
        builder->current->last_child = element;
      }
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
  if (builder->current == nullptr) {
    builder->stray_ends++;
    return;
  }
  builder->open_depth--;
  builder->current = builder->current->parent;
}

UiBuilder UiBuilder::BeginRoot(FocusManager *focus, ResourcePack *res, F32 w, F32 h, UiArena *arena)
{
  UiBuilder builder = {};
  if (arena) {
    builder.arena = arena;
    arena->EnsureInitialized();
    arena->Reset();
  } else {
    builder.owned_arena.EnsureInitialized();
    builder.arena = &builder.owned_arena;
  }
  builder.res = res;
  builder.focus = focus;
  builder.current = nullptr;
  builder.wrap_width = w;
  UiBuilderElement *root = EnterElement(&builder);
  root->hash = Fnv64::HashInit();
  root->w = builder.DimPx(w);
  root->h = builder.DimPx(h);
  root->layout_type = UiLayoutType::ROW;
  builder.result.root = root;
  builder.result.arena = builder.arena;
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
  current->id = GetArena()->strbuf.AddStr(id);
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
  element->resource = builder->GetArena()->strbuf.AddStr(resource);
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

// Text that breaks into lines at the width layout gives its element (the
// wrap width is only a first guess; see Layout). Its natural size is the
// widest line, so a parent that doesn't stretch it still fits the text.
void UiBuilder::WrapText(std::string_view resource, std::string_view text, Rgba color)
{
  BeginRow();
  UiBuilderElement *element = current;
  SetDims(DimProp(1), DimAuto());
  element->resource = GetArena()->strbuf.AddStr(resource);
  element->text = GetArena()->strbuf.AddStr(text);
  element->media_type = UiMediaType::WRAP_TEXT;
  element->color = Th(color);
  element->wrap_width = wrap_width;
  End();
}

// Markdown as wrapped, styled text: laid out at the width layout gives the
// element (see WrapText). The source is parsed here, or not at all when it is
// unchanged since a recent frame (see MdParseCached).
void UiBuilder::Markdown(std::string_view source, Rgba color, std::string_view image_base)
{
  markdown_docs.push_back({MdParseCached(source), std::string(image_base)});
  BeginRow();
  UiBuilderElement *element = current;
  SetDims(DimProp(1), DimAuto());
  element->media_type = UiMediaType::MARKDOWN;
  element->color = Th(color);
  element->wrap_width = wrap_width;
  element->markdown_index = markdown_docs.size() - 1;
  End();
}

void UiBuilder::MediaText(std::string_view resource, std::string_view text, ExactColor color)
{
  TTF_Font *font = res->GetFont(resource);
  assert(font != nullptr);

  int w = res->MeasureWidth(font, text);
  UiBuilderElement *element = PlaceMedia(this, UiMediaType::TEXT, resource, w, TTF_GetFontHeight(font));
  element->color = color.rgba;
  element->text = GetArena()->strbuf.AddStr(text);
}

UiBuilderResult UiBuilder::Leak()
{
  if (current != nullptr) {
    assert(false && "Unclosed element somewhere");
  }

  result.element_count = GetArena()->element_count;
  result.res = res;
  result.markdown_docs = std::move(markdown_docs);
  if (arena == &owned_arena) {
    result.owned_arena = std::move(owned_arena);
    result.arena = &result.owned_arena;
  } else {
    result.arena = arena;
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
  if (arena == &owned_arena) {
    owned_arena.Destroy();
  }
}
