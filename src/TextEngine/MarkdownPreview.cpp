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
static constexpr F32 CELL_HALF = 8;   // half the space between table columns (MdLayoutStyle::cell_padding)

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

auto MarkdownPreview::ScrollToBlock(int block) -> void
{
  this->scroll = 0;
  for (size_t l = 0; block >= 0 && l < this->lines.size(); l++) {
    if (this->lines[l].block == block) {
      this->scroll = this->stack.tops[l];
      break;
    }
  }
}

// A highlighted code line: its text in colored pieces, each where it falls in
// the line. `from` is the byte offset in the line the text starts at.
static void _PvDrawCodeRuns(GfxBuilder &gfx, ResourcePack &res, const std::string &code, size_t from,
                            const std::vector<MdCodeRun> &runs, F32 x, F32 y)
{
  const Rgba plain = Th(0xDDDDDDFF);
  size_t to = from + code.size();
  auto put = [&](size_t a, size_t b, Rgba color) {
    if (b <= a) return;
    F32 at = x + GetTextSize(res, MdFontId(MD_CODE), std::string_view(code).substr(0, a - from)).x;
    gfx.AddText(MdFontId(MD_CODE), std::string_view(code).substr(a - from, b - a), color, {at, y, 0, 0});
  };
  size_t at = from;
  for (const MdCodeRun &run : runs) {
    size_t a = Math::Max((size_t)run.start, at), b = Math::Min((size_t)run.end, to);
    if (b <= a) continue;
    put(at, a, plain);
    put(a, b, run.color);
    at = b;
  }
  put(at, to, plain);
}

auto MarkdownPreview::SourceLineAtTop() const -> int
{
  if (this->lines.empty()) return -1;
  // The line whose top is nearest the view's top edge: the last one above it,
  // or the next one down when that is nearer.
  const std::vector<F32> &tops = this->stack.tops;
  size_t l = std::upper_bound(tops.begin(), tops.end(), this->scroll) - tops.begin();
  l = l > 0 ? l - 1 : 0;
  if (l + 1 < tops.size() && tops[l + 1] - this->scroll < this->scroll - tops[l]) l++;
  // The line's block, or the nearest one above it with a source line (a rule has none).
  for (int b = this->lines[l].block; b >= 0; b--) {
    if (this->doc.blocks[b].source_line >= 0) return this->doc.blocks[b].source_line;
  }
  return -1;
}

static bool InRect(const Rect &rect, Vector2f point)
{
  return point.x >= rect.x && point.x < rect.x + rect.w && point.y >= rect.y && point.y < rect.y + rect.h;
}

auto MarkdownPreview::Contains(Vector2f point) const -> bool
{
  return InRect(this->viewport, point);
}

auto MarkdownPreview::OverLink(Vector2f point) const -> bool
{
  for (const LinkBox &box : this->link_boxes) {
    if (InRect(box.rect, point)) return true;
  }
  return false;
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
  this->code_colors.assign(this->doc.blocks.size(), {});
  for (size_t b = 0; b < this->doc.blocks.size(); b++) {
    const MdBlock &block = this->doc.blocks[b];
    if (block.kind == MdBlockKind::CODE && !block.lang.empty()) {
      this->code_colors[b] = MdHighlightCode(editor.hl, block.lang, MdCodeLines(block.code));
    }
  }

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

  if (this->pending_line >= 0) {
    // The last block that starts at or above the line, at the top.
    int block = -1;
    for (size_t b = 0; b < this->doc.blocks.size(); b++) {
      int at = this->doc.blocks[b].source_line;
      if (at >= 0 && at <= this->pending_line) block = (int)b;
    }
    this->ScrollToBlock(block);
    this->pending_line = -1;
  }

  this->link_boxes.clear();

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

    if (line.kind == MdLineKind::TABLE_ROW && !line.columns.empty()) {
      // The grid: a rule above the row, a rule at each column's edge (between
      // the cells' text), and a rule under the table's last row.
      F32 left = text_x - CELL_HALF, right = text_x + line.columns.back() + CELL_HALF;
      bool next_row = l + 1 < this->lines.size() && this->lines[l + 1].block == line.block;
      F32 bottom = next_row ? doc_top + tops[l + 1] : y + height;
      gfx.AddRect(Th(0x444444FF), {left, y, right - left, 1});
      for (size_t c = 0; c + 1 < line.columns.size(); c++) {
        gfx.AddRect(Th(0x444444FF), {text_x + line.columns[c] - CELL_HALF, y, 1, bottom - y});
      }
      gfx.AddRect(Th(0x444444FF), {right - 1, y, 1, bottom - y});
      if (!next_row) gfx.AddRect(Th(0x444444FF), {left, y + height - 1, right - left, 1});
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
    if (line.header_row && line.columns.empty()) gfx.AddRect(Th(0x444444FF), {text_x, y + height - 1, text_w, 1});

    const std::vector<MdCodeRun> *runs = nullptr;
    if (line.kind == MdLineKind::CODE && line.code_block >= 0 && (size_t)line.code_block < this->code_colors.size() &&
        line.code_line < this->code_colors[line.code_block].size() && !line.segments.empty()) {
      runs = &this->code_colors[line.code_block][line.code_line];
    }
    if (runs && !runs->empty()) {
      _PvDrawCodeRuns(gfx, res, line.segments[0].text, line.code_col, *runs, left, y);
      continue;
    }

    // Fonts of different sizes on one line share a baseline: each is drawn
    // lower by how much less it rises above the line's tallest.
    F32 line_ascent = 0;
    for (const MdSegment &seg : line.segments) line_ascent = Math::Max(line_ascent, _PvAscent(res, seg.style));

    for (const MdSegment &seg : line.segments) {
      F32 x = left + seg.x;
      bool code_span = (seg.style & MD_CODE) && line.kind != MdLineKind::CODE;
      if (code_span || seg.link >= 0) {
        F32 w = GetTextSize(res, MdFontId(seg.style), seg.text).x;
        if (code_span) gfx.AddRect(Th(0x262626FF), {x, y, w, height});
        if (seg.link >= 0) {
          Rect box = {x, y, w, height};
          this->link_boxes.push_back({box, seg.link});
          if (InRect(box, this->mouse)) gfx.AddRect(Th(0x444444FF), box); // the link under the pointer
        }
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
  case SDL_EVENT_MOUSE_MOTION:
    this->mouse = {event.motion.x, event.motion.y}; // the link under it is highlighted by the next Draw
    return false;
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    Vector2f at = {event.button.x, event.button.y};
    if (!this->Contains(at)) return false;
    editor.is_focused = true; // as a click in the text view does
    if (event.button.button != SDL_BUTTON_LEFT) return true;
    for (const LinkBox &box : this->link_boxes) {
      if (at.x < box.rect.x || at.x >= box.rect.x + box.rect.w || at.y < box.rect.y || at.y >= box.rect.y + box.rect.h) {
        continue;
      }
      if (box.link >= 0 && (size_t)box.link < this->doc.links.size()) {
        const std::string &target = this->doc.links[box.link];
        if (target.size() > 1 && target[0] == '#') {
          // A heading in this document: scroll to it. The editor's window opens anything else.
          int block = MdFindHeading(this->doc, std::string_view(target).substr(1));
          if (block >= 0) this->ScrollToBlock(block);
        } else {
          editor.preview_link_requested = target;
        }
      }
      break;
    }
    return true;
  }
  case SDL_EVENT_TEXT_INPUT:
    // Read-only: typing goes nowhere, and the text behind the view stays as it is.
    return editor.is_focused;
  default:
    return false;
  }
}
