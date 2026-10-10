#include "UI/Scrollbar.hpp"
#include <algorithm>

#define SCROLLBAR_THICKNESS 10.0f
#define SCROLLBAR_INSET      2.0f   // the thumb's, from the track's sides
#define SCROLLBAR_MIN_THUMB 24.0f

static struct
{
  F32 scale = 1.0f;
  Rgba track = 0xFFFFFF22;
  Rgba thumb = 0xFFFFFF66;
  Vector2f mouse = {-1, -1};
} _frame;

void ScrollbarSetFrame(F32 scale, Rgba track, Rgba thumb, Vector2f mouse)
{
  _frame.scale = scale;
  _frame.track = track;
  _frame.thumb = thumb;
  _frame.mouse = mouse;
}

auto ScrollbarThickness() -> F32
{
  return SCROLLBAR_THICKNESS * _frame.scale;
}

// Along the bar: where (x, y) is, where the track starts and how long it and
// the thumb are.
static auto _Along(const Scrollbar &bar, F32 x, F32 y) -> F32
{
  return bar.axis == ScrollAxis::VERTICAL ? y : x;
}

static auto _TrackStart(const Scrollbar &bar) -> F32
{
  return bar.axis == ScrollAxis::VERTICAL ? bar.track.y : bar.track.x;
}

static auto _TrackLength(const Scrollbar &bar) -> F32
{
  return bar.axis == ScrollAxis::VERTICAL ? bar.track.h : bar.track.w;
}

static auto _ThumbStart(const Scrollbar &bar) -> F32
{
  return bar.axis == ScrollAxis::VERTICAL ? bar.thumb.y : bar.thumb.x;
}

static auto _ThumbLength(const Scrollbar &bar) -> F32
{
  return bar.axis == ScrollAxis::VERTICAL ? bar.thumb.h : bar.thumb.w;
}

void Scrollbar::Place(Rect area, ScrollAxis along, F32 viewport, F32 max, F32 offset, F32 end_gap)
{
  this->axis = along;
  this->max_offset = max;
  F32 thickness = std::min(ScrollbarThickness(), along == ScrollAxis::VERTICAL ? area.w : area.h);
  if (max <= 0 || viewport <= 0 || thickness <= 0) {
    this->Hide();
    return;
  }

  if (along == ScrollAxis::VERTICAL) {
    this->track = {area.x + area.w - thickness, area.y, thickness, std::max(area.h - end_gap, 0.0f)};
  } else {
    this->track = {area.x, area.y + area.h - thickness, std::max(area.w - end_gap, 0.0f), thickness};
  }

  F32 length = _TrackLength(*this);
  F32 thumb_length = std::clamp(length * viewport / (viewport + max), std::min(SCROLLBAR_MIN_THUMB * _frame.scale, length), length);
  F32 thumb_start = _TrackStart(*this) + (length - thumb_length) * std::clamp(offset / max, 0.0f, 1.0f);
  if (along == ScrollAxis::VERTICAL) {
    this->thumb = {this->track.x, thumb_start, thickness, thumb_length};
  } else {
    this->thumb = {thumb_start, this->track.y, thumb_length, thickness};
  }
}

void Scrollbar::Hide()
{
  this->track = {};
  this->thumb = {};
  this->max_offset = 0;
  this->dragging = false;
}

bool Scrollbar::Visible() const
{
  return this->track.w > 0 && this->track.h > 0;
}

bool Scrollbar::Contains(F32 x, F32 y) const
{
  const Rect &r = this->track;
  return this->Visible() && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

bool Scrollbar::Press(F32 x, F32 y, F32 *offset)
{
  if (!this->Contains(x, y)) return false;
  F32 at = _Along(*this, x, y);
  F32 thumb_start = _ThumbStart(*this), thumb_length = _ThumbLength(*this);
  if (at >= thumb_start && at < thumb_start + thumb_length) {
    this->grab = at - thumb_start;
  } else {
    this->grab = thumb_length / 2;
  }
  this->dragging = true;
  *offset = this->DragTo(x, y);
  return true;
}

auto Scrollbar::DragTo(F32 x, F32 y) const -> F32
{
  F32 travel = _TrackLength(*this) - _ThumbLength(*this);
  if (travel <= 0) return 0;
  F32 thumb_start = _Along(*this, x, y) - this->grab - _TrackStart(*this);
  return std::clamp(thumb_start / travel, 0.0f, 1.0f) * this->max_offset;
}

void Scrollbar::Release()
{
  this->dragging = false;
}

// The thumb a little more opaque under the mouse, and more while dragged.
static auto _Brighter(Rgba color, F32 factor) -> Rgba
{
  U32 alpha = std::min<U32>((U32)((color & 0xFF) * factor), 0xFF);
  return (color & 0xFFFFFF00) | alpha;
}

void Scrollbar::Draw(GfxBuilder &gfx) const
{
  if (!this->Visible()) return;
  bool hovered = this->Contains(_frame.mouse.x, _frame.mouse.y);
  if (hovered || this->dragging) {
    gfx.AddRect(_frame.track, this->track);
  }

  Rect shown = this->thumb;
  F32 inset = SCROLLBAR_INSET * _frame.scale;
  if (this->axis == ScrollAxis::VERTICAL) {
    shown.x += inset;
    shown.w -= inset * 2;
  } else {
    shown.y += inset;
    shown.h -= inset * 2;
  }
  Rgba color = this->dragging ? _Brighter(_frame.thumb, 2.0f) : hovered ? _Brighter(_frame.thumb, 1.5f) : _frame.thumb;
  gfx.AddRect(color, shown);
}
