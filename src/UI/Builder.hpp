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
    AUTO,
    PX,
    PROPORTION
  };
  
  type Type;
  F32 Value;
};

enum class UiLayoutType
{
  ROW, COLUMN, TABLE, SCREEN
};

enum class UiMediaType
{
  NONE,
  TEXT,
  IMAGE
};

struct UiBuilderElement
{
  UiLayoutType layout_type;
  UZ columns;
  UZ rows;
  UiDimension w;
  UiDimension h;
  UiBuilderElement *parent;
  UiBuilderElement *child;
  UiBuilderElement *next;
  F32 padding_x;
  F32 padding_y;
  F32 align_x;
  F32 align_y;
  bool clip;
  
  Rgba color;
  
  // TODO: For borders, doesn't look very nice though
  Rgba color_top;
  Rgba color_bottom;
  Rgba color_left;
  Rgba color_right;
  
  UiMediaType media_type;
  F32 media_size;
  Str id;
  Str resource;
  Str text;
  
  U64 hash;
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
  static auto BeginRoot(FocusManager *focus, ResourcePack *res, F32 width, F32 height) -> UiBuilder;
  auto BeginRow() -> void;
  auto BeginColumn() -> void;
  auto BeginTable(UZ columns, UZ rows) -> void;
  auto BeginScreen() -> void;
  auto End() -> void;
  
  // One offs
  auto Spring(F32 power) -> void;
  
  // Element properties
  auto SetPadding(F32 x, F32 y) -> void;
  auto SetDims(UiDimension w, UiDimension h) -> void;
  auto SetAlign(F32 x, F32 y) -> void;
  auto SetID(ConstCStr id) -> void;
  auto SetBorder(Rgba color_top, Rgba color_bottom, Rgba color_left, Rgba color_right) -> void;
  auto SetBorder(Rgba color) -> void;
  auto SetColor(Rgba color) -> void;
  auto SetClip(bool clip) -> void;
  
  // Focus
  auto IsHovered() -> bool;
  auto IsFocused() -> bool;
  auto IsClicked() -> bool;
  auto IsPressed() -> bool;
  
  // Dimension generators
  auto DimPx(F32 value) -> UiDimension;
  auto DimProp(F32 value) -> UiDimension;
  auto DimAuto() -> UiDimension;
  
  auto MediaImage(ConstCStr resource, F32 size, Rgba color = 0xFFFFFFFF) -> void;
  auto MediaText(ConstCStr resource, ConstCStr text, Rgba color) -> void;
  
  auto Leak() -> UiBuilderResult;
  
  auto Free() -> void;
};

auto PrintElement(UiBuilderElement *element, UZ indent = 0) -> void;

#endif // BUILDER_HPP