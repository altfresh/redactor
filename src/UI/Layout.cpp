#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "UI/Layout.hpp"
#include "UI/Builder.hpp"
#include "UI/Focus.hpp"
#include "Gfx/ResourcePack.hpp"
#include <SDL3_ttf/SDL_ttf.h>
#include <optional>
#include <string>

void FitProportionsToSize(FlexDimension *dimensions, UZ count, F32 size)
{
  F32 total_size_taken = 0;
  F32 total_proportion = 0;
  for (UZ i = 0; i < count; i++) {
    total_size_taken += dimensions[i].size;
    total_proportion += dimensions[i].proportion;
  }

  if (total_proportion == 0.0f) {
    total_proportion = 1.0f;
  }

  F32 fitting_size = size - total_size_taken;
  for (UZ i = 0; i < count; i++) {
    dimensions[i].size += (dimensions[i].proportion / total_proportion) * fitting_size;
    total_size_taken += dimensions[i].size;
  }
}

// Clamps every size to its min and max; a clamped one stops flexing
// (proportion 0). Whether any was clamped.
static bool ClampSizesToMinMax(FlexDimension *dimensions, UZ count)
{
  bool clamped = false;
  for (UZ i = 0; i < count; i++) {
    if (dimensions[i].size < dimensions[i].min_size || dimensions[i].size > dimensions[i].max_size) clamped = true;
  }
  FitSizesToMinMax(dimensions, count);
  return clamped;
}

void FitSizesToMinMax(FlexDimension *dimensions, UZ count)
{
  for (UZ i = 0; i < count; i++) {
    if (dimensions[i].size < dimensions[i].min_size)  {
      dimensions[i].size = dimensions[i].min_size;
      dimensions[i].proportion = 0.0f; // Final size is decided!
    } else if (dimensions[i].size > dimensions[i].max_size) {
      dimensions[i].size = dimensions[i].max_size;
      dimensions[i].proportion = 0.0f; // Final size is decided!
    }
  }
}

// Shares `size` out by proportion, then again among the ones still flexing
// each time one hits its min or max, until none does. Each round fixes at
// least one more, so `count` rounds are enough.
void FitLayoutDimensions(FlexDimension *dimensions, UZ count, F32 size)
{
  FitProportionsToSize(dimensions, count, size);
  for (UZ round = 0; round <= count && ClampSizesToMinMax(dimensions, count); round++) {
    FitProportionsToSize(dimensions, count, size);
  }
}

F32 CalculateAutoSize(FlexDimension *dimensions, UZ count)
{
  F32 total_size_taken = 0;

  for (UZ i = 0; i < count; i++) {
    total_size_taken += dimensions[i].size;
  }

  return total_size_taken;
}

F32 CalculateMaxSize(FlexDimension *dimensions, UZ count)
{
  F32 max_size = LAYOUT_DIMENSION_MIN;
  for (UZ i = 0; i < count; i++) {
    if (dimensions[i].size > max_size) {
      max_size = dimensions[i].size;
    }
  }

  return max_size;
}

LayoutTable::LayoutTable(UZ columns, UZ rows)
{
  this->width = columns;
  this->height = rows;
  this->table.resize(columns*rows);
}

UZ LayoutTable::Put(Tracked<Vector2f> size)
{
  UZ slot = this->index++;
  this->table[slot] = size;
  return slot;
}

auto LayoutTable::GetRects() -> std::vector<Tracked<Rect>>
{
  if (this->index < this->width * this->height) {
    assert(false && "Not enough elements in the table");
  }

  std::vector<Tracked<Rect>> rects;
  rects.resize(this->width*this->height);
  std::vector<FlexDimension> dimensions_x;
  dimensions_x.resize(this->width);
  std::vector<FlexDimension> dimensions_y;
  dimensions_y.resize(this->height);

  for (UZ i = 0; i < this->height; i++) {
    for (UZ j = 0; j < this->width; j++) {
      dimensions_x[j].min_size = Math::Max(dimensions_x[j].min_size, this->table[i * this->width + j].value.x);
    }
  }

  for (UZ i = 0; i < this->width; i++) {
    for (UZ j = 0; j < this->height; j++) {
      dimensions_y[j].min_size = Math::Max(dimensions_y[j].min_size, this->table[j * this->width + i].value.y);
    }
  }

  FitLayoutDimensions(dimensions_x.data(), this->width, CalculateAutoSize(dimensions_x.data(), this->width));
  FitLayoutDimensions(dimensions_y.data(), this->height, CalculateAutoSize(dimensions_y.data(), this->height));

  F32 x = 0;
  for (UZ i = 0; i < this->width; i++) {
    F32 y = 0;
    for (UZ j = 0; j < this->height; j++) {
      UZ cell_index = j * this->width + i;

      rects[cell_index] = table.at(cell_index).Derive<Rect>({x, y, dimensions_x[i].size, dimensions_y[j].size});
      y += dimensions_y[j].size;
    }
    x += dimensions_x[i].size;
  }

  return rects;
}

static LayoutResultObj *_AddResultObj(LayoutResult *Result)
{
  LayoutResultObj *obj = &Result->results[Result->count++];
  *obj = {}; // the buffer is reused, so start from zero like a fresh one
  return obj;
}

UZ ChildCount(UiBuilderElement *element)
{
  return element->child_count;
}

void PrintFlexDimension(FlexDimension *dimension)
{
  printf("Size: %f, MinSize: %f, max_size: %f, Proportion: %f\n", dimension->size, dimension->min_size, dimension->max_size, dimension->proportion);
}

auto WrapLines(ResourcePack *res, std::string_view font_id, std::string_view text, F32 width)
    -> std::vector<std::string_view>
{
  std::vector<std::string_view> lines;
  std::optional<ScopedFontPhase> layout_phase;
  if (res) layout_phase.emplace(*res, FontPhase::LAYOUT);
  TTF_Font *font = res ? res->GetFont(font_id) : nullptr;
  bool wrap = font && width > 0;

  size_t para_start = 0;
  while (true) {
    size_t para_end = text.find('\n', para_start);
    if (para_end == std::string_view::npos) para_end = text.size();
    std::string_view para = text.substr(para_start, para_end - para_start);

    size_t pos = 0;
    while (true) {
      std::string_view rest = para.substr(pos);
      // A break right at the end of the paragraph ends it: no empty line after.
      if (pos > 0 && rest.empty()) break;
      size_t fit = rest.size();
      if (wrap && !rest.empty()) {
        int measured_w = 0;
        size_t measured_len = 0;
        if (TTF_MeasureString(font, rest.data(), rest.size(), (int)width, &measured_w, &measured_len)) {
          fit = measured_len;
        }
      }
      if (fit >= rest.size()) {
        lines.push_back(rest);
        break;
      }
      // Break after the last space that fits; with none, cut the word where
      // the line fills, on a character boundary.
      size_t space = fit > 0 ? rest.rfind(' ', fit - 1) : std::string_view::npos;
      if (space != std::string_view::npos && space > 0) {
        lines.push_back(rest.substr(0, space));
        pos += space + 1;
      } else {
        size_t cut = fit > 0 ? fit : 1;
        while (cut > 1 && cut < rest.size() && (static_cast<unsigned char>(rest[cut]) & 0xC0) == 0x80) --cut;
        lines.push_back(rest.substr(0, cut));
        pos += cut;
      }
    }

    if (para_end >= text.size()) break;
    para_start = para_end + 1;
  }
  return lines;
}

// The width of the widest line of `text`, unbroken.
static F32 WrapNaturalWidth(ResourcePack *res, std::string_view font_id, std::string_view text)
{
  if (!res) return 0;
  std::optional<ScopedFontPhase> layout_phase;
  if (res) layout_phase.emplace(*res, FontPhase::LAYOUT);
  TTF_Font *font = res->GetFont(font_id);
  if (!font) return 0;
  F32 widest = 0;
  size_t para_start = 0;
  while (true) {
    size_t para_end = text.find('\n', para_start);
    if (para_end == std::string_view::npos) para_end = text.size();
    std::string para(text.substr(para_start, para_end - para_start));
    int w = 0, h = 0;
    TTF_GetStringSize(font, para.c_str(), para.size(), &w, &h);
    widest = Math::Max(widest, (F32)w);
    if (para_end >= text.size()) break;
    para_start = para_end + 1;
  }
  return widest;
}

// How wide `text` is in layout units. Layout units are the UI's base units,
// measured in the layout fonts; the text is drawn in the render fonts, which
// can be wider, so the larger of the two is taken (as MarkdownView::Measure
// does) so that neighbouring segments don't overlap.
static F32 MarkdownTextWidth(ResourcePack *res, U8 style, std::string_view text, F32 scale)
{
  if (!res) return 0;
  auto width_in = [res, style, text](FontPhase phase) -> F32 {
    ScopedFontPhase font_phase(*res, phase);
    TTF_Font *font = res->GetFont(MdFontId(style));
    if (!font) return 0;
    return (F32)res->MeasureWidth(font, text);
  };
  F32 layout_width = width_in(FontPhase::LAYOUT);
  if (scale <= 0) return layout_width;
  return Math::Max(layout_width, width_in(FontPhase::RENDER) / scale);
}

// How tall each kind of markdown line is in the fonts it is drawn in.
static MdLineHeights MarkdownLineHeights(ResourcePack *res)
{
  MdLineHeights heights;
  std::optional<ScopedFontPhase> layout_phase;
  if (res) layout_phase.emplace(*res, FontPhase::LAYOUT);
  auto height_of = [res](const char *font_id) -> F32 {
    TTF_Font *font = res ? res->GetFont(font_id) : nullptr;
    return font ? (F32)TTF_GetFontHeight(font) : 16.0f;
  };
  heights.text = height_of("font.ui");
  heights.code = height_of("font.ui.code");
  heights.heading[1] = height_of("font.ui.h1");
  heights.heading[2] = height_of("font.ui.h2");
  heights.heading[3] = height_of("font.ui.h3");
  return heights;
}

// Laid-out markdown, kept across frames and layout passes. Measuring text is
// most of the cost, and an unchanged document at an unchanged width is laid out
// the same way every time, so its lines and their stack are kept, keyed by the
// document (its pointer: the entry holds the document, so it can't be reused
// for another), the width, the scale and the line heights.
struct MdLayoutEntry
{
  RefCnt<const MdDoc> doc;
  F32 width = 0;
  F32 scale = 0;
  // Its images: the folder they're found in, and the FileImages generation
  // their sizes are from (an image that changes lays it out again).
  std::string image_base;
  const ResourcePack *images_res = nullptr;
  U64 images_generation = 0;
  MdLineHeights heights;
  std::vector<MdLine> lines;
  MdStack stack;
  F32 widest = 0;
};

static UZ md_layout_runs = 0;

static bool SameLineHeights(const MdLineHeights &a, const MdLineHeights &b)
{
  return a.text == b.text && a.code == b.code && a.rule == b.rule &&
         std::equal(a.heading, a.heading + 4, b.heading);
}

// The layout cache holds the last few documents, most recent first, and at
// most this many lines in all (so long documents can't fill it).
constexpr size_t MD_LAYOUT_CACHE_ENTRIES = 8;
constexpr size_t MD_LAYOUT_CACHE_LINES = 200000;

static const MdLayoutEntry &MarkdownLayout(const RefCnt<const MdDoc> &doc, F32 width,
                                           ResourcePack *res, F32 scale, const std::string &image_base)
{
  static std::vector<MdLayoutEntry> cache;

  MdLineHeights heights = MarkdownLineHeights(res);
  U64 generation = res ? res->file_images.generation : 0;
  for (size_t i = 0; i < cache.size(); i++) {
    const MdLayoutEntry &entry = cache[i];
    if (entry.doc.get() == doc.get() && entry.width == width && entry.scale == scale &&
        SameLineHeights(entry.heights, heights) && entry.image_base == image_base && entry.images_res == res &&
        entry.images_generation == generation) {
      std::rotate(cache.begin(), cache.begin() + i, cache.begin() + i + 1);
      return cache.front();
    }
  }

  md_layout_runs++;
  MdLayoutEntry entry;
  entry.doc = doc;
  entry.width = width;
  entry.scale = scale;
  entry.heights = heights;
  MdMeasure measure = [res, scale](U8 style, std::string_view text) {
    return MarkdownTextWidth(res, style, text, scale);
  };
  // Images by their files' paths, loaded as they're asked for (a renderer
  // is needed to load them; without one, each shows as its alt text).
  MdImageSize image_size;
  if (res && res->renderer) {
    image_size = [res, &image_base](std::string_view src) -> std::optional<MdImageExtent> {
      std::string path = ResolveImagePath(image_base, src);
      const FileImages::Entry *image = res->file_images.Get(*res, path);
      if (!image) return std::nullopt;
      return MdImageExtent{image->w, image->h, path};
    };
  }
  entry.lines = MdLayoutDoc(*doc, width, measure, MdLayoutStyle{}, image_size);
  entry.image_base = image_base;
  entry.images_res = res;
  entry.images_generation = res ? res->file_images.generation : 0;
  entry.stack = MdStackLines(entry.lines, heights);
  // Its width is its widest line, its height the stack of its lines.
  for (const MdLine &line : entry.lines) {
    F32 indent = line.indent + line.quote * 12.0f;
    if (line.kind == MdLineKind::IMAGE) {
      entry.widest = Math::Max(entry.widest, indent + line.image_w);
      continue;
    }
    for (const MdSegment &seg : line.segments) {
      entry.widest = Math::Max(entry.widest, indent + seg.x + MarkdownTextWidth(res, seg.style, seg.text, scale));
    }
  }
  cache.insert(cache.begin(), std::move(entry));

  size_t lines = 0;
  for (size_t i = 0; i < cache.size(); i++) lines += cache[i].lines.size();
  while (cache.size() > 1 && (cache.size() > MD_LAYOUT_CACHE_ENTRIES || lines > MD_LAYOUT_CACHE_LINES)) {
    lines -= cache.back().lines.size();
    cache.pop_back();
  }
  return cache.front();
}

UZ LayoutMarkdownRuns()
{
  return md_layout_runs;
}

LayoutResultObj *LayoutCalcAutoSize(LayoutResult *result, UiBuilderElement *element)
{
  FlexDimension2d my_dimensions = {};
  my_dimensions.x.max_size = LAYOUT_DIMENSION_MAX;
  my_dimensions.y.max_size = LAYOUT_DIMENSION_MAX;

  if (element->w.type == UiDimension::Type::PX) {
    F32 width = element->w.value;
    my_dimensions.x.min_size = width;
    my_dimensions.x.max_size = width;
    my_dimensions.x.size = width;
  }
  if (element->h.type == UiDimension::Type::PX) {
    F32 height = element->h.value;
    my_dimensions.y.min_size = height;
    my_dimensions.y.max_size = height;
    my_dimensions.y.size = height;
  }

  if (element->w.type == UiDimension::Type::PROPORTION) {
    my_dimensions.x.proportion = element->w.value;
  }
  if (element->h.type == UiDimension::Type::PROPORTION) {
    my_dimensions.y.proportion = element->h.value;
  }

  if (element->media_type == UiMediaType::MARKDOWN) {
    LayoutResultObj *obj = _AddResultObj(result);
    obj->element = element;
    obj->end = result->count;
    const UiMarkdownSource *source = result->markdown_docs && element->markdown_index < result->markdown_docs->size()
      ? &(*result->markdown_docs)[element->markdown_index]
      : nullptr;
    RefCnt<const MdDoc> doc = source ? source->doc : RefCnt<const MdDoc>();

    // Laid out at the width it has been given so far (see LayoutSettleWrapWidths).
    F32 width = element->wrap_width > 0 ? element->wrap_width : LAYOUT_DIMENSION_MAX;
    obj->wrap_first = result->md_lines.size();
    obj->wrap_count = 0;
    if (doc) {
      const MdLayoutEntry &laid = MarkdownLayout(doc, width, result->res, result->scale, source->image_base);
      obj->wrap_count = laid.lines.size();
      result->md_lines.insert(result->md_lines.end(), laid.lines.begin(), laid.lines.end());
      result->md_tops.insert(result->md_tops.end(), laid.stack.tops.begin(), laid.stack.tops.end());
      result->md_heights.insert(result->md_heights.end(), laid.stack.heights.begin(), laid.stack.heights.end());
      my_dimensions.x.size = laid.widest;
      my_dimensions.y.size = laid.stack.total;
    }
    my_dimensions.x.content = my_dimensions.x.size;
    my_dimensions.y.content = my_dimensions.y.size;
    obj->size = my_dimensions;
    return obj;
  }

  if (element->media_type == UiMediaType::WRAP_TEXT) {
    LayoutResultObj *obj = _AddResultObj(result);
    obj->element = element;
    obj->end = result->count;
    F32 line_height = 0;
    if (result->res) {
      ScopedFontPhase layout_phase(*result->res, FontPhase::LAYOUT);
      TTF_Font *font = result->res->GetFont(element->resource);
      line_height = font ? (F32)TTF_GetFontHeight(font) : 0;
    }

    std::vector<std::string_view> lines = WrapLines(result->res, element->resource, element->text, element->wrap_width);
    obj->wrap_first = result->wrap_lines.size();
    obj->wrap_count = lines.size();
    result->wrap_lines.insert(result->wrap_lines.end(), lines.begin(), lines.end());

    // Its width is the widest line, unless its parent stretches it (a
    // proportional width); its height is the lines it breaks into at the
    // width it has been given so far.
    my_dimensions.x.size = WrapNaturalWidth(result->res, element->resource, element->text);
    my_dimensions.y.size = line_height * (F32)lines.size();
    my_dimensions.x.content = my_dimensions.x.size;
    my_dimensions.y.content = my_dimensions.y.size;
    obj->size = my_dimensions;
    return obj;
  }

  LayoutResultObj *obj = _AddResultObj(result);
  LayoutResultObj *current = nullptr;
  // How much room the children take, apart from the element's own size: what
  // a scrolling element scrolls through, even when it has a fixed size.
  Vector2f children = {0, 0};
  bool stacks_children = element->layout_type == UiLayoutType::ROW || element->layout_type == UiLayoutType::COLUMN ||
                         element->layout_type == UiLayoutType::TABLE;
  for (UiBuilderElement *child = element->child; child; child = child->next)
  {
    LayoutResultObj *child_result = LayoutCalcAutoSize(result, child);
    if (current == nullptr) {
      obj->child = child_result;
      current = child_result;
    } else {
      current->next = child_result;
      current = child_result;
    }

    switch (element->layout_type) {
    case UiLayoutType::ROW:
      my_dimensions.x.size += child_result->size.x.size;
      my_dimensions.y.size = Math::Max(child_result->size.y.size, my_dimensions.y.size);
      children.x += child_result->size.x.size;
      children.y = Math::Max(children.y, child_result->size.y.size);
      break;
    case UiLayoutType::COLUMN:
    case UiLayoutType::TABLE:
      my_dimensions.y.size += child_result->size.y.size;
      my_dimensions.x.size = Math::Max(child_result->size.x.size, my_dimensions.x.size);
      children.y += child_result->size.y.size;
      children.x = Math::Max(children.x, child_result->size.x.size);
      break;
    case UiLayoutType::SCREEN:
    default:
      break;
    }
  }

  my_dimensions.x.size = Math::Clamp(my_dimensions.x.size, my_dimensions.x.min_size, my_dimensions.x.max_size);
  my_dimensions.y.size = Math::Clamp(my_dimensions.y.size, my_dimensions.y.min_size, my_dimensions.y.max_size);

  my_dimensions.x.content = my_dimensions.x.size;
  my_dimensions.y.content = my_dimensions.y.size;
  // A fixed size (DimPx) clamps the size, not the content: a fixed-height
  // scrolling column still scrolls through all its children.
  if (stacks_children && element->child) {
    if (element->w.type == UiDimension::Type::PX) my_dimensions.x.content = Math::Max(my_dimensions.x.content, children.x);
    if (element->h.type == UiDimension::Type::PX) my_dimensions.y.content = Math::Max(my_dimensions.y.content, children.y);
  }

  // See UiBuilder::IgnoreContentSize; `content` (above) still has the children.
  if (element->ignore_content_size) {
    if (element->w.type == UiDimension::Type::PROPORTION) my_dimensions.x.size = my_dimensions.x.min_size;
    if (element->h.type == UiDimension::Type::PROPORTION) my_dimensions.y.size = my_dimensions.y.min_size;
  }

  my_dimensions.x.size += element->padding_x * 2;
  my_dimensions.y.size += element->padding_y * 2;

  obj->element = element;
  obj->size = my_dimensions;
  obj->end = result->count;
  return obj;
}

// The children's sizes are kept in `scratch` while their own children are fitted,
// so each node takes its own slice and nothing is reused until the next pass.
void LayoutFitProportions(LayoutResultObj *obj, ScratchArena &scratch)
{
  FlexDimension *dimensions = (FlexDimension *)scratch.Alloc(sizeof(FlexDimension) * ChildCount(obj->element));
  UZ index = 0;

  F32 inner_width = obj->size.x.size - obj->element->padding_x * 2;
  F32 inner_height = obj->size.y.size - obj->element->padding_y * 2;

  switch (obj->element->layout_type) {
  case UiLayoutType::ROW:
    for (LayoutResultObj *child = obj->child; child; child = child->next) {
      FitLayoutDimensions(&child->size.y, 1, inner_height);
      dimensions[index++] = child->size.x;
    }

    FitLayoutDimensions(dimensions, index, inner_width);

    index = 0;
    for (LayoutResultObj *child = obj->child; child; child = child->next) {
      child->size.x = dimensions[index++];
      LayoutFitProportions(child, scratch);
    }
    break;
  case UiLayoutType::COLUMN:
    for (LayoutResultObj *child = obj->child; child; child = child->next) {
      FitLayoutDimensions(&child->size.x, 1, inner_width);
      dimensions[index++] = child->size.y;
    }

    FitLayoutDimensions(dimensions, index, inner_height);

    index = 0;
    for (LayoutResultObj *child = obj->child; child; child = child->next) {
      child->size.y = dimensions[index++];
      LayoutFitProportions(child, scratch);
    }
    break;
  case UiLayoutType::SCREEN:
    for (LayoutResultObj *child = obj->child; child; child = child->next) {
      FitLayoutDimensions(&child->size.x, 1, inner_width);
      FitLayoutDimensions(&child->size.y, 1, inner_height);
      LayoutFitProportions(child, scratch);
    }
    break;
  case UiLayoutType::TABLE:
  default:
    for (LayoutResultObj *child = obj->child; child; child = child->next) {
      FitLayoutDimensions(&child->size.x, 1, inner_width);
      dimensions[index++] = child->size.y;
    }
    FitLayoutDimensions(dimensions, index, inner_height);
    index = 0;
    for (LayoutResultObj *child = obj->child; child; child = child->next) {
      child->size.y = dimensions[index++];
      LayoutFitProportions(child, scratch);
    }
    break;
  }
  
}

void LayoutPosition(LayoutResultObj *obj, FocusManager *focus, Vector2f offset)
{
  F32 inner_width = obj->size.x.size - obj->element->padding_x * 2;
  F32 inner_height = obj->size.y.size - obj->element->padding_y * 2;

  F32 content_height = obj->size.y.content;
  F32 content_width = obj->size.x.content;
 
  F32 scroll_x = 0;
  F32 scroll_y = 0;
  auto *focus_element = focus->Get(obj->element->hash);
  if (focus_element) {
    focus_element->scroll_max = {Math::Max(content_width - inner_width, 0.0f),
                                 Math::Max(content_height - inner_height, 0.0f)};
    if (focus_element->scroll_direction == ScrollDirection::VERTICAL) {
      scroll_y = Math::ClampPeg<F32>(-focus_element->scroll.y, 0, content_height-inner_height);
      focus_element->scroll.y = -scroll_y;
    } else if (focus_element->scroll_direction == ScrollDirection::HORIZONTAL)  {
      scroll_x = Math::ClampPeg<F32>(-focus_element->scroll.x, 0, content_width-inner_width);
      focus_element->scroll.x = -scroll_x;
    }
  }

  F32 offset_x = offset.x + obj->element->padding_x - scroll_x;
  F32 offset_y = offset.y + obj->element->padding_y - scroll_y;

  for (LayoutResultObj *child = obj->child; child; child = child->next) {
    F32 align_offs_x = (inner_width - child->size.x.size) * obj->element->align_x;
    F32 align_offs_y = (inner_height - child->size.y.size) * obj->element->align_y;

    switch (obj->element->layout_type) {
    case UiLayoutType::ROW:
      LayoutPosition(child, focus, {offset_x + align_offs_x, offset_y + align_offs_y});
      offset_x += child->size.x.size;
      break;
    case UiLayoutType::COLUMN:
    case UiLayoutType::TABLE:
      LayoutPosition(child, focus, {offset_x + align_offs_x, offset_y + align_offs_y});
      offset_y += child->size.y.size;
      break;
    case UiLayoutType::SCREEN:
    default:
      LayoutPosition(child, focus, {offset_x + align_offs_x, offset_y + align_offs_y});
      break;
    }
  }

  obj->rect = {offset.x, offset.y, obj->size.x.size, obj->size.y.size};
}

void LayoutScale(LayoutResultObj *obj, F32 scale)
{
  obj->rect.x *= scale;
  obj->rect.y *= scale;
  obj->rect.w *= scale;
  obj->rect.h *= scale;
  for (LayoutResultObj *child = obj->child; child; child = child->next) {
    LayoutScale(child, scale);
  }
}

void LayoutClip(LayoutResultObj *obj, Rect clip_rect, bool clipped)
{
  obj->clipped = clipped;
  obj->clip_rect = clip_rect;

  bool clip = obj->element->overflow_x == UiOverflow::CLIP || obj->element->overflow_y == UiOverflow::CLIP
           || obj->element->overflow_x == UiOverflow::SCROLL || obj->element->overflow_y == UiOverflow::SCROLL;
  if (clip) {
    if (clipped) {
      Rect actual;
      if (SDL_GetRectIntersectionFloat(&clip_rect, &obj->rect, &actual)) {
        clip_rect = actual;
      } else {
        // Wholly outside the parent's clip: nothing of it shows.
        clip_rect = {obj->rect.x, obj->rect.y, 0, 0};
      }
    } else {
      clip_rect = obj->rect;
    }
    clipped = true;
  }

  for (LayoutResultObj *child = obj->child; child; child = child->next) {
    LayoutClip(child, clip_rect, clipped);
  }
}

// Each WRAP_TEXT takes the width fitting gave it, for its lines. Returns
// whether any width changed: then the layout runs again, as the lines (and so
// the heights above them) depend on it.
static bool LayoutSettleWrapWidths(LayoutResultObj *obj)
{
  bool changed = false;
  if (obj->element->media_type == UiMediaType::WRAP_TEXT || obj->element->media_type == UiMediaType::MARKDOWN) {
    F32 width = obj->size.x.size;
    if (width > 0 && width != obj->element->wrap_width) {
      obj->element->wrap_width = width;
      changed = true;
    }
  }
  for (LayoutResultObj *child = obj->child; child; child = child->next) {
    changed = LayoutSettleWrapWidths(child) || changed;
  }
  return changed;
}

void Layout(UiBuilderResult *builder_result, FocusManager *focus, F32 scale, LayoutResult *out)
{
  // The fit pass gives the widths, and a width doesn't depend on the lines, so
  // a second pass is normally the last one.
  constexpr int MAX_LAYOUT_PASSES = 4;
  LayoutResult &result = *out;
  result.res = builder_result->res;
  result.scale = scale;
  result.markdown_docs = &builder_result->markdown_docs;
  if (builder_result->element_count > result.results_capacity) {
    result.results = ArrayBox<LayoutResultObj>::Make(builder_result->element_count);
    result.results_capacity = builder_result->element_count;
  }
  LayoutResultObj *root = nullptr;
  for (int pass = 0; pass < MAX_LAYOUT_PASSES; pass++) {
    result.count = 0;
    result.fit_scratch.Reset();
    result.wrap_lines.clear();
    result.md_lines.clear();
    result.md_tops.clear();
    result.md_heights.clear();
    root = LayoutCalcAutoSize(&result, builder_result->root);
    root->size.x.size = root->size.x.min_size;
    root->size.y.size = root->size.y.min_size;
    LayoutFitProportions(root, result.fit_scratch);
    if (!LayoutSettleWrapWidths(root)) break;
  }
  LayoutPosition(root, focus, {0, 0});
  LayoutScale(root, scale);
  LayoutClip(root, {0, 0, 100000000, 100000000}, false);
}
