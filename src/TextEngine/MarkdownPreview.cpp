#include "MarkdownPreview.hpp"
#include "Gfx/ResourcePack.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/TextEngine.hpp"
#include "UI/Theme.hpp"
#include <SDL3_ttf/SDL_ttf.h>
#include <algorithm>

// The colors are MarkdownView's (the Agent panel's replies), in the theme.
static constexpr F32 PAD = 16;        // the text's inset from the view's edges
static constexpr F32 WHEEL_STEP = 40; // px per wheel notch
static constexpr F32 RULE_PAD = 4;    // space above and below a rule
static constexpr F32 QUOTE_BAR = 3;   // a blockquote's bar, as wide as drawn
static constexpr F32 CODE_PAD = 8;    // a code block's text sits this far in from its background
static constexpr F32 QUOTE_STEP = 12; // per blockquote level: the bar and its space (MdLayoutStyle::quote_step)

static F32 _PvAscent(ResourcePack &res, U8 style)
{
  TTF_Font *font = res.GetFont(MdFontId(style));
  return font ? (F32)TTF_GetFontAscent(font) : 0;
}

static F32 _PvFontHeight(ResourcePack &res, const char *font_id)
{
  TTF_Font *font = res.GetFont(font_id);
  return font ? (F32)TTF_GetFontHeight(font) : 20.0f;
}

// The color of a run, as MarkdownView draws it.
static Rgba _PvRunColor(const MdLine &line, const MdSegment &seg)
{
  if (line.kind == MdLineKind::CODE) return Th(0xDDDDDDFF);
  if (seg.style & MD_CODE) return Th(0xE6C07BFF);
  if (seg.style & MD_LINK) return Th(0x7AA2F7FF);
  if (line.heading > 0) return Th(0xFFFFFFFF);
  if (seg.style & MD_STRIKE) return Th(0x8A8A8AFF);
  return Th(0xDDDDDDFF);
}

auto MarkdownPreview::Contains(Vector2f point) const -> bool
{
  return point.x >= this->viewport.x && point.x < this->viewport.x + this->viewport.w &&
         point.y >= this->viewport.y && point.y < this->viewport.y + this->viewport.h;
}

auto MarkdownPreview::Layout(Editor &editor, ResourcePack &res, F32 text_w) -> void
{
  if (editor.buffer.revision == this->revision && text_w == this->width) return;
  this->revision = editor.buffer.revision;
  this->width = text_w;

  std::string text;
  for (size_t i = 0; i < editor.buffer.lines.size(); i++) {
    if (i > 0) text += '\n';
    text += editor.buffer.lines[i].data;
  }

  // Widths are measured as they're drawn: the render phase's fonts.
  ScopedFontPhase phase(res, FontPhase::RENDER);
  MdMeasure measure = [&](U8 style, std::string_view t) { return GetTextSize(res, MdFontId(style), t).x; };
  this->doc = MdParse(text);
  this->lines = MdLayoutDoc(this->doc, text_w, measure, {});

  MdLineHeights heights;
  heights.text = _PvFontHeight(res, "font.ui");
  heights.code = _PvFontHeight(res, "font.ui.code") + 2;
  heights.heading[1] = _PvFontHeight(res, "font.ui.h1");
  heights.heading[2] = _PvFontHeight(res, "font.ui.h2");
  heights.heading[3] = _PvFontHeight(res, "font.ui.h3");
  this->stack = MdStackLines(this->lines, heights);
}

auto MarkdownPreview::Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void
{
  this->viewport = view;
  F32 text_w = Math::Max(view.w - 2 * PAD, 10.0f);
  this->Layout(editor, res, text_w);

  F32 content_h = this->stack.total + 2 * PAD;
  this->scroll = std::clamp(this->scroll, 0.0f, std::max(0.0f, content_h - view.h));

  gfx.AddRect(Th(0x1E1E1EFF), view);
  gfx.BeginClip(view);

  // From the last line that starts at or above the top of the view, down to
  // the bottom of it.
  const std::vector<F32> &tops = this->stack.tops;
  size_t first = std::upper_bound(tops.begin(), tops.end(), this->scroll) - tops.begin();
  first = first > 0 ? first - 1 : 0;
  F32 doc_top = view.y + PAD - this->scroll;
  F32 text_x = view.x + PAD;

  for (size_t l = first; l < this->lines.size(); l++) {
    const MdLine &line = this->lines[l];
    F32 y = doc_top + tops[l];
    if (y > view.y + view.h) break;
    F32 height = this->stack.heights[l];

    if (line.kind == MdLineKind::RULE) {
      gfx.AddRect(Th(0x444444FF), {text_x, y + RULE_PAD, text_w, 1});
      continue;
    }

    // Blockquote bars, then the list indent (which includes the bars' space).
    for (int q = 0; q < line.quote; q++) {
      gfx.AddRect(Th(0x444444FF), {text_x + q * QUOTE_STEP, y, QUOTE_BAR, height});
    }
    F32 left = text_x + line.indent;
    if (line.kind == MdLineKind::CODE) {
      gfx.AddRect(Th(0x262626FF), {left, y, text_x + text_w - left, height});
      left += CODE_PAD;
    }
    if (line.header_row) gfx.AddRect(Th(0x444444FF), {text_x, y + height - 1, text_w, 1});

    // Fonts of different sizes on one line share a baseline: each is drawn
    // lower by how much less it rises above the line's tallest.
    F32 line_ascent = 0;
    for (const MdSegment &seg : line.segments) line_ascent = Math::Max(line_ascent, _PvAscent(res, seg.style));

    for (const MdSegment &seg : line.segments) {
      F32 x = left + seg.x;
      if ((seg.style & MD_CODE) && line.kind != MdLineKind::CODE) {
        F32 w = GetTextSize(res, MdFontId(seg.style), seg.text).x;
        gfx.AddRect(Th(0x262626FF), {x, y, w, height});
      }
      F32 drop = line_ascent - _PvAscent(res, seg.style);
      gfx.AddText(MdFontId(seg.style), seg.text, _PvRunColor(line, seg), {x, y + drop, 0, 0});
    }
  }

  gfx.EndClip();
}

auto MarkdownPreview::Event(Editor &editor, SDL_Event &event) -> bool
{
  switch (event.type) {
  case SDL_EVENT_MOUSE_WHEEL: {
    if (!this->Contains({event.wheel.mouse_x, event.wheel.mouse_y})) return false;
    F32 wy = event.wheel.y;
    if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) wy = -wy;
    this->scroll -= wy * WHEEL_STEP;
    return true;
  }
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
    if (!this->Contains({event.button.x, event.button.y})) return false;
    editor.is_focused = true; // as a click in the text view does
    return true;
  case SDL_EVENT_TEXT_INPUT:
    // Read-only: typing goes nowhere, and the text behind the view stays as it is.
    return editor.is_focused;
  default:
    return false;
  }
}
