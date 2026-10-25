#include "Basics/Box.hpp"
#pragma once

#include "Basics/Math.hpp"
#include "UI/Builder.hpp"
#include "UI/Markdown.hpp"
#include "UI/Focus.hpp"
#include <string_view>
#include <vector>

struct ResourcePack;

#define LAYOUT_DIMENSION_MAX 1e10f
#define LAYOUT_DIMENSION_MIN -1e10f

struct FlexDimension
{
  F32 proportion;
  F32 content;
  F32 size;
  F32 min_size;
  F32 max_size;
};

template <class T>
struct Tracked
{
  U64 id;
  T value;
  
  inline
  Tracked() {}

  inline
  Tracked(U64 _id, T _value) : id(_id), value(_value) {}

  template <class T2>
  auto Derive(T2 val) -> Tracked<T2> 
  {
    return Tracked<T2>(id, val);
  }
};

struct LayoutTable
{
  std::vector<Tracked<Vector2f>> table;
  UZ width;
  UZ height;
  UZ index=0;

  LayoutTable(UZ width, UZ height);

  /* returns the index of the new element */
  UZ Put(Tracked<Vector2f> size);
  std::vector<Tracked<Rect>> GetRects();
};

struct FlexDimension2d
{
  FlexDimension x;
  FlexDimension y;
};

struct LayoutResultObj
{
  Rect rect;
  bool clipped;
  Rect clip_rect;
  UiBuilderElement *element;
  FlexDimension2d size;
  LayoutResultObj *child;
  LayoutResultObj *next;
  UZ end; // the index after its last descendant's in LayoutResult::results
  // WRAP_TEXT: its lines, in LayoutResult::wrap_lines from wrap_first.
  UZ wrap_first = 0;
  UZ wrap_count = 0;
};

struct LayoutResult
{
  ArrayBox<LayoutResultObj> results;
  UZ count;
  ResourcePack *res = nullptr;
  F32 scale = 1; // the window's scale: the drawn text is that much wider than the layout's
  std::vector<std::string_view> wrap_lines; // the lines of every WRAP_TEXT, in order
  // MARKDOWN: the lines of every one, in order, with each line's top and
  // height (layout units, from its element's top).
  const std::vector<std::shared_ptr<const MdDoc>> *markdown_docs = nullptr;
  std::vector<MdLine> md_lines;
  std::vector<F32> md_tops;
  std::vector<F32> md_heights;
};

// Breaks `text` into lines no wider than `width` (layout units) in the font
// `font_id`: at spaces, and a word wider than the line is cut where the line
// fills. '\n' always breaks. A width of 0 or less doesn't break at all.
auto WrapLines(ResourcePack *res, std::string_view font_id, std::string_view text, F32 width)
    -> std::vector<std::string_view>;

auto FitProportionsToSize(FlexDimension *dimensions, UZ count, F32 size) -> void;
auto FitSizesToMinMax(FlexDimension *dimensions, UZ count) -> void;
auto FitLayoutDimensions(FlexDimension *dimensions, UZ count, F32 size) -> void;
auto CalculateAutoSize(FlexDimension *dimensions, UZ count) -> F32;
auto CalculateMaxSize(FlexDimension *dimensions, UZ count) -> F32;

LayoutResult Layout(UiBuilderResult *result, FocusManager *focus, F32 scale);

// How many times a markdown document has been laid out, rather than served
// from the layout cache. For tests.
auto LayoutMarkdownRuns() -> UZ;
