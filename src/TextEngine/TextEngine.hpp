#ifndef REDACTOR_TEXTENGINE_HPP
#define REDACTOR_TEXTENGINE_HPP

#include "Basics/Vec.hpp"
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
  rgba color;
};

struct TextSegs
{
  Vec<TextSeg> list;
};

struct TextViewInfo
{
  Str           font_id;
  F32           scroll;
  rect          view_box;
  Buffer        buffer;
  BufferCurs    cursor;
  TextSegs     *segs;
};

Vector2d GetTextSize(ResourcePack &resources, Str font_id, Str text);

auto BufWordSeg(Buffer buf) -> TextSegs;
void TxtViewDraw(TextViewInfo &info, GfxBuilder &builder, ResourcePack &resources);
auto TxtViewMap(TextViewInfo &info, ResourcePack &resources, Vector2d point) -> Option<BufferCurs>;

#endif