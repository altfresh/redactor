#pragma once

#include "Ext/HighlightScopes.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/TextEngine.hpp"

void DrawMinimap(
  GfxBuilder &gfx,
  Rect minimap_rect,
  Buffer &buffer,
  const std::vector<TextLine> &lines,
  F32 scroll,
  F32 content_height,
  F32 viewport_height,
  const HighlightScopes &hl,
  I32 tab_width,
  const std::vector<GutterDiffKind> *gutter_diffs = nullptr,
  const std::vector<struct ConflictBlock> *conflict_blocks = nullptr,
  const std::vector<BufferRange> *selections = nullptr);

F32 MinimapMapClick(
  Rect minimap_rect,
  F32 click_y,
  Buffer &buffer,
  F32 content_height,
  F32 viewport_height);
