#include "Minimap.hpp"
#include "UI/Theme.hpp"
#include "Basics/Math.hpp"
#include "TextEngine/MergeConflict.hpp"
#include "TextEngine/Tabs.hpp"
#include <cmath>

#define MINIMAP_LINE_HEIGHT 2.0f
#define MINIMAP_CHAR_WIDTH  1.2f
#define MINIMAP_PADDING     2.0f

static Rgba WithAlpha(Rgba color, U8 alpha)
{
  return (color & 0xFFFFFF00) | alpha;
}

// How far the editor is scrolled, from 0 (top) to 1 (bottom).
static F32 ScrollRatio(F32 scroll, F32 content_height, F32 viewport_height)
{
  return Math::Clamp(scroll / (content_height - viewport_height + 0.001f), 0.0f, 1.0f);
}

// Mirrors TextEngine.cpp's IsConflictLine: true if `line` falls inside a
// merge conflict marker block, markers included.
static bool IsConflictLine(const std::vector<ConflictBlock> *conflict_blocks, I32 line)
{
  if (!conflict_blocks) return false;
  for (const auto &blk : *conflict_blocks) {
    if (blk.Contains(line)) return true;
  }
  return false;
}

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
  const std::vector<GutterDiffKind> *gutter_diffs,
  const std::vector<ConflictBlock> *conflict_blocks,
  const std::vector<BufferRange> *selections)
{
  Rgba bg_color = hl.GetOr(hl.Map("editor.background"), {0x222222FF}).color;
  gfx.AddRect(bg_color, minimap_rect);
  gfx.BeginClip(minimap_rect);

  I32 total_lines = (I32)buffer.lines.size();
  if (total_lines == 0 || content_height <= 0) {
    gfx.EndClip();
    return;
  }

  F32 minimap_total_height = total_lines * MINIMAP_LINE_HEIGHT;
  F32 usable_width = minimap_rect.w - MINIMAP_PADDING * 2;

  F32 viewport_ratio = viewport_height / content_height;
  if (viewport_ratio > 1.0f) viewport_ratio = 1.0f;

  F32 minimap_scroll = 0;
  if (minimap_total_height > minimap_rect.h) {
    minimap_scroll = ScrollRatio(scroll, content_height, viewport_height) * (minimap_total_height - minimap_rect.h);
  }

  I32 first_line = (I32)floor(minimap_scroll / MINIMAP_LINE_HEIGHT);
  I32 last_line = Math::Min<I32>(first_line + (I32)ceil(minimap_rect.h / MINIMAP_LINE_HEIGHT), total_lines - 1);
  F32 offset_y = -fmod(minimap_scroll, MINIMAP_LINE_HEIGHT);

  Rgba sel_color = hl.GetOr(hl.Map("editor.selection"), hl.GetOr(hl.Map("editor.line_highlight"), {0x555555FF})).color;

  // Draw code segments — one rect per segment, skip offscreen
  for (I32 i = first_line; i <= last_line; i++) {
    F32 line_y = minimap_rect.y + (i - first_line) * MINIMAP_LINE_HEIGHT + offset_y;

    // Columns as drawn, worked out once for the line. Most lines have no
    // tab, and then they're the same.
    const std::string &data = buffer.lines[i].data;
    std::vector<I32> vcols;
    if (data.find('\t') != std::string::npos) vcols = TabsVisualColumns(data, tab_width);
    auto vcol = [&](I32 c) {
      if (vcols.empty() || c <= 0) return c;
      return c < (I32)vcols.size() ? vcols[c] : vcols.back();
    };

    // Draw git diff marker on minimap left edge (conflict markers take
    // priority — see TextEngine.cpp's gutter rendering for why).
    if (IsConflictLine(conflict_blocks, i)) {
      gfx.AddRect(0xFFA500FF, {minimap_rect.x, line_y, 2.0f, MINIMAP_LINE_HEIGHT});
    } else if (gutter_diffs && i >= 0 && i < (I32)gutter_diffs->size()) {
      GutterDiffKind kind = (*gutter_diffs)[i];
      if (kind == GutterDiffKind::ADDED) {
        gfx.AddRect(0x28A745FF, {minimap_rect.x, line_y, 2.0f, MINIMAP_LINE_HEIGHT});
      } else if (kind == GutterDiffKind::MODIFIED) {
        gfx.AddRect(0x007ACCFF, {minimap_rect.x, line_y, 2.0f, MINIMAP_LINE_HEIGHT});
      } else if (kind == GutterDiffKind::DELETED) {
        gfx.AddRect(0xE5534BFF, {minimap_rect.x, line_y, 2.0f, MINIMAP_LINE_HEIGHT});
      }
    }

    if (selections) {
      for (const auto &sel : *selections) {
        if (i >= sel.from.line && i <= sel.to.line) {
          I32 col_from = vcol((i == sel.from.line) ? sel.from.column : 0);
          F32 sel_x = MINIMAP_PADDING + col_from * MINIMAP_CHAR_WIDTH;
          F32 sel_w;

          if (i < sel.to.line) {
            sel_w = usable_width - sel_x;
          } else {
            I32 col_to = vcol(sel.to.column);
            sel_w = (col_to - col_from) * MINIMAP_CHAR_WIDTH;
            if (sel_x + sel_w > usable_width) {
              sel_w = usable_width - sel_x;
            }
          }

          if (sel_w > 0 && sel_x < usable_width) {
            gfx.AddRect(sel_color, {minimap_rect.x + sel_x, line_y, sel_w, MINIMAP_LINE_HEIGHT});
          }
        }
      }
    }

    if (i >= (I32)lines.size()) {
      // No highlight data — draw with default text color
      I32 len = vcol((I32)buffer.lines[i].length);
      if (len > 0) {
        Rgba text_color = hl.GetOr(hl.Map("editor.text"), {0xEEEEEEFF}).color;
        F32 seg_x = MINIMAP_PADDING;
        F32 seg_w = Math::Min((F32)len * MINIMAP_CHAR_WIDTH, usable_width - seg_x);
        gfx.AddRect(WithAlpha(text_color, 180), {minimap_rect.x + seg_x, line_y, seg_w, MINIMAP_LINE_HEIGHT});
      }
      continue;
    }

    for (auto &seg : lines[i].segments) {
      if (seg.range.to.column <= seg.range.from.column) continue;
      I32 col_from = vcol(seg.range.from.column);
      I32 col_to = vcol(seg.range.to.column);

      F32 seg_x = MINIMAP_PADDING + col_from * MINIMAP_CHAR_WIDTH;
      if (seg_x >= usable_width) continue;

      F32 seg_w = (col_to - col_from) * MINIMAP_CHAR_WIDTH;
      if (seg_x + seg_w > usable_width) {
        seg_w = usable_width - seg_x;
      }

      Rect seg_rect = {minimap_rect.x + seg_x, line_y, seg_w, MINIMAP_LINE_HEIGHT};
      gfx.AddRect(WithAlpha(seg.color, 180), seg_rect);
    }
  }

  // Draw viewport indicator
  F32 indicator_y;
  F32 indicator_h;
  if (minimap_total_height <= minimap_rect.h) {
    indicator_y = minimap_rect.y + (scroll / content_height) * minimap_total_height;
    indicator_h = viewport_ratio * minimap_total_height;
  } else {
    F32 scroll_ratio = ScrollRatio(scroll, content_height, viewport_height);
    indicator_y = minimap_rect.y + scroll_ratio * (minimap_rect.h - viewport_ratio * minimap_rect.h);
    indicator_h = viewport_ratio * minimap_rect.h;
  }

  indicator_h = Math::Max(indicator_h, 10.0f);
  Rect indicator_rect = {minimap_rect.x, indicator_y, minimap_rect.w, indicator_h};
  gfx.AddRect(Th(0xFFFFFF22), indicator_rect);

  gfx.EndClip();
}

F32 MinimapMapClick(
  Rect minimap_rect,
  F32 click_y,
  Buffer &buffer,
  F32 content_height,
  F32 viewport_height)
{
  I32 total_lines = (I32)buffer.lines.size();
  F32 minimap_total_height = total_lines * MINIMAP_LINE_HEIGHT;

  F32 viewport_ratio = viewport_height / content_height;
  if (viewport_ratio > 1.0f) viewport_ratio = 1.0f;

  F32 relative_y = click_y - minimap_rect.y;
  F32 target_scroll;

  if (minimap_total_height <= minimap_rect.h) {
    F32 ratio = relative_y / minimap_total_height;
    target_scroll = ratio * content_height - viewport_height * 0.5f;
  } else {
    F32 ratio = relative_y / minimap_rect.h;
    target_scroll = ratio * (content_height - viewport_height);
  }

  F32 max_scroll = content_height - viewport_height;
  if (max_scroll < 0) max_scroll = 0;
  target_scroll = Math::Clamp(target_scroll, 0.0f, max_scroll);
  return target_scroll;
}
