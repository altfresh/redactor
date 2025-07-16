#pragma once

#include "Basics/Math.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/Buffer.hpp"

struct TextView
{
  F32 scroll;
};

struct TextSeg
{
  
  BufferRange range;
  Rgba color;
};

struct TextViewInfo
{
  std::string_view font_id;
  F32              scroll;
  Rect             view_box;
  Buffer           buffer;
  BufferCurs       cursor;
  const HighlightScopes &hl;
  const std::vector<TextSeg> &segs;
};

Vector2f GetTextSize(ResourcePack &resources, std::string_view font_id, std::string_view text);

void TxtViewDraw(TextViewInfo &info, GfxBuilder &builder, ResourcePack &resources);
auto TxtViewMap(TextViewInfo &info, ResourcePack &resources, Vector2f point) -> std::optional<BufferCurs>;
