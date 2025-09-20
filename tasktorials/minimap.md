What the minimap should do
- Render a tiny overview of the entire document along the right edge.
- Show the current viewport as a highlighted rectangle.
- Allow clicking and dragging inside the minimap to jump/scroll the editor.
- Be disabled in views where it doesn’t make sense (e.g., diff/table view), at least initially.

Core pieces to implement
1) State and layout
- Add a boolean flag to enable/disable the minimap (e.g., show_minimap).
- Add a Rect minimap_rect inside the Editor for hit-testing and painting.
- Set minimap_rect in Editor::SetRect:
    - Width: a fixed pixel width (e.g., 80 px).
    - Position: stick to the right side of the editor rect.
    - Height: same as the editor rect.
    - Reduce the main text rect width by the minimap width when visible.

2) Document metrics for mapping
- You already have a way to compute doc height and view box via the editor’s text view info (Height(), view_box, scroll).
- Use:
    - doc_height = computed height of the whole document.
    - view_height = editor content height (the visible height).
    - scroll = current scroll offset.
- The viewport rectangle inside the minimap is:
    - top = minimap_rect.y + (scroll / doc_height) * minimap_rect.h
    - height = (view_height / doc_height) * minimap_rect.h
- Clamp edge cases (doc_height <= view_height => full view).

3) Rendering the minimap
- Start simple: draw a background panel and a per-line density bar.
    - For each line, compute a small vertical stripe height as max(1 px, minimap_rect.h / line_count).
    - Color intensity = min(1.0, line_length / kMaxLineLen) to approximate density.
    - You can later add syntax-aware colors by sampling your existing highlight segments, but keep the first version grayscale for speed.
- Draw the current viewport as a semi-transparent overlay rectangle on top.

4) Interaction
- Mouse click inside minimap -> jump to a proportional scroll:
    - ratio = (mouseY - minimap_rect.y) / minimap_rect.h
    - target_scroll = ratio * (doc_height - view_height)
    - Clamp target_scroll to [0, doc_height - view_height].
- Mouse drag inside minimap -> keep updating target_scroll as above while dragging.
- Mouse wheel inside minimap -> adjust target_scroll similarly to the main view.

5) When to show/hide
- Hide minimap in these cases initially:
    - Table view open (CSV as table)
    - Diff view
    - Very small docs (line_count below a threshold, or doc_height <= view_height)
- You can expose a toggle in settings or a shortcut later (e.g., Ctrl+M).

6) Performance considerations
- Don’t rebuild colors/shapes every frame unless necessary.
- Cache per-line “density” values and recompute on edits that change those lines.
- Draw coarse granularity: if line_count >> minimap_height, aggregate multiple lines into one row to avoid overdrawing.
- You can throttle minimap updates during rapid edits if needed.

7) Suggested structure
- New module: Minimap (Minimap.hpp/.cpp)
    - Responsibilities:
        - SetRect(Rect)
        - Draw(GfxBuilder&, const Buffer&, F32 doc_height, F32 view_height, F32 scroll)
        - HandleMouseDown/Move/Up(x, y, buttons, ...) returning an optional target_scroll
    - Keep it stateless with minimal data (only rect and transient drag state).
- Editor integration points:
    - In SetRect: compute minimap_rect when enabled.
    - In Draw: compute doc metrics (doc_height, view_height, scroll) and call minimap.Draw after rendering text.
    - In Event: if mouse is inside minimap_rect, handle click/drag to update target_scroll accordingly.

8) Mapping math summary (copy-paste ready)
- To compute viewport rect inside minimap:
    - top = minimap.y + (scroll / max(1, doc_height)) * minimap.h
    - height = (view_height / max(1, doc_height)) * minimap.h
- To compute scroll from a minimap Y:
    - ratio = clamp((y - minimap.y) / minimap.h, 0, 1)
    - target_scroll = ratio * max(0, doc_height - view_height)

9) Future enhancements
- Syntax-colored blocks by sampling highlight segments per line.
- Hover preview (small magnified tooltip of the area).
- Show search matches, diagnostics, and git diff markers on the minimap.
- Smooth follow while dragging, with visual snapping to paragraph boundaries.
- Adaptive width and opacity based on window size.

A concrete code scaffolding:
- A minimal Minimap.hpp/.cpp with a small drawing API and hit-testing
- Edits in Editor to lay it out, render, and handle input
- A simple grayscale density calculation that’s O(lines) and updated on edits

Below is a minimal, self-contained “Minimap” module and the integration edits. It adds:
- A lightweight Minimap component that renders a tiny per-line density view and viewport rectangle.
- Click-and-drag in the minimap to jump/scroll.
- Automatic hide in diff/table views and small docs.
- Layout that reserves a fixed width to the right for the minimap.

Add this new file

```c++
// Minimap.hpp
#pragma once

#include "Basics/Math.hpp"
#include "Gfx/Graphics.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Ext/HighlightScopes.hpp"
#include "TextEngine/Buffer.hpp"

struct Minimap {
  Rect rect{};
  bool enabled{false};
  bool dragging{false};
  F32  width_px{80.0f};

  void SetRect(const Rect& editor_rect) {
    rect = editor_rect;
    rect.x = editor_rect.x + editor_rect.w - width_px;
    rect.w = width_px;
  }

  static bool Contains(const Rect& r, I32 x, I32 y) {
    return x >= r.x && x < (r.x + r.w) && y >= r.y && y < (r.y + r.h);
  }

  // y -> target_scroll mapping
  static F32 MapYToScroll(F32 y, const Rect& r, F32 doc_h, F32 view_h) {
    F32 track = r.h <= 0 ? 1.0f : r.h;
    F32 ratio = (y - r.y) / track;
    if (ratio < 0) ratio = 0;
    if (ratio > 1) ratio = 1;
    F32 max_scroll = doc_h - view_h;
    if (max_scroll < 0) max_scroll = 0;
    return ratio * max_scroll;
  }

  // Compute viewport rect inside minimap
  static Rect ViewportRect(const Rect& r, F32 doc_h, F32 view_h, F32 scroll) {
    F32 h = (doc_h <= 0) ? r.h : (view_h / doc_h) * r.h;
    if (h < 6) h = 6; // minimum visibility
    if (h > r.h) h = r.h;
    F32 top = (doc_h <= 0) ? 0 : (scroll / doc_h) * r.h;
    if (top < 0) top = 0;
    if (top + h > r.h) top = r.h - h;
    return Rect{r.x, r.y + top, r.w, h};
  }

  // Handle input
  bool HandleMouseDown(I32 x, I32 y, F32 doc_h, F32 view_h, F32& out_target_scroll) {
    if (!enabled) return false;
    if (!Contains(rect, x, y)) return false;
    dragging = true;
    out_target_scroll = MapYToScroll((F32)y, rect, doc_h, view_h);
    return true;
  }

  bool HandleMouseMove(I32 x, I32 y, F32 doc_h, F32 view_h, F32& out_target_scroll) {
    if (!enabled || !dragging) return false;
    out_target_scroll = MapYToScroll((F32)y, rect, doc_h, view_h);
    return true;
  }

  void HandleMouseUp() { dragging = false; }

  // Simple grayscale per-line density + viewport overlay
  void Draw(GfxBuilder& gfx, ResourcePack& res, const Buffer& buffer, const HighlightScopes& hl, F32 doc_h, F32 view_h, F32 scroll) {
    if (!enabled) return;

    Rgba bg = hl.GetOr(hl.Map("editor.background"), {0x222222FF}).color;
    Rgba bar = {0xFFFFFFFF};
    bar.a = 0x33;
    Rgba vp  = hl.GetOr(hl.Map("editor.line_highlight"), {0x4C6AD4FF}).color;
    vp.a = 0x88;

    // Background panel
    gfx.AddRect(bg, rect);

    // Nothing to draw if no lines
    if (buffer.line_count == 0 || rect.h <= 0 || rect.w <= 0) {
      // Viewport overlay still helps indicate position
      Rect vpr = ViewportRect(rect, doc_h, view_h, scroll);
      gfx.AddRect(vp, vpr);
      return;
    }

    // Aggregate lines into stripes
    const F32 h = rect.h;
    const F32 stripe_h = h / (F32)buffer.line_count;
    const F32 min_h = 1.0f;

    // Determine a rough normalization for density color
    // Sample a percentile-like cap to avoid overly bright long lines
    I32 max_len_cap = 1;
    for (UZ i = 0; i < buffer.line_count; i += (buffer.line_count / 64 + 1)) {
      I32 len = buffer.LineLength((I32)i);
      if (len > max_len_cap) max_len_cap = len;
    }
    F32 inv_cap = 1.0f / (F32)max_len_cap;

    F32 y = rect.y;
    for (UZ i = 0; i < buffer.line_count; ++i) {
      I32 len = buffer.LineLength((I32)i);
      F32 intensity = len <= 0 ? 0.05f : 0.05f + 0.95f * ((F32)len * inv_cap);
      if (intensity > 1.0f) intensity = 1.0f;

      Rgba c = bar;
      c.r = (U8)(c.r * intensity);
      c.g = (U8)(c.g * intensity);
      c.b = (U8)(c.b * intensity);

      F32 h_i = stripe_h < min_h ? min_h : stripe_h;
      if (y > rect.y + rect.h) break;
      gfx.AddRect(c, Rect{rect.x + 2, y, rect.w - 4, h_i});
      y += stripe_h;
    }

    // Viewport overlay
    Rect vpr = ViewportRect(rect, doc_h, view_h, scroll);
    gfx.AddRect(vp, vpr);
  }
};
```


```c++
// ... existing code ...
#include "Ext/Treesitter.hpp"
#include "TableView.hpp"
#include <chrono>

#include "Minimap.hpp"

struct EditorFileTarget
{
  bool is_file;
  std::string filename;
};

struct Editor
{
  Buffer buffer;
// ... existing code ...
  TxtActionLog action_log;

  std::chrono::time_point<std::chrono::system_clock> completions_debounce;

  // Minimap
  Minimap minimap;
  bool show_minimap = true;
  Rect full_rect{};

  Editor(const Editor &other) = delete;
// ... existing code ...
  void SetRect(Rect rect);
  void Draw(GfxBuilder &gfx, ResourcePack &resources);
// ... existing code ...
};
```

in Redactor.cpp
```c++
// ... existing code ...
#include "TextEngine/TxtActionLog.hpp"
#include <cctype>
#include <chrono>
#include <stdexcept>

using namespace std::chrono_literals;

static
auto _EdStage(Editor &editor) -> void
{
  editor.action_log.NewBatch(); 
}

static
auto _EdGetViewInfo(Editor &editor) -> TextViewInfo
{
  TextViewInfo view {
    .font_id = "font.code",
    .scroll = editor.view.scroll,
    .view_box = editor.rect,
    .buffer = editor.buffer,
    .cursor_a = editor.cursor_a,
    .cursor_b = editor.cursor_b,
    .is_focused = editor.is_focused,
    .hl = editor.hl,
    .lines = !editor.is_diff ? editor.ts.GetSegments() : editor.diff_segments
  };

  return view;
}
// ... existing code ...
void Editor::SetRect(Rect rect)
{
  this->full_rect = rect;

  // Decide visibility
  bool can_show = !this->is_diff && !this->table_view;
  this->minimap.enabled = this->show_minimap && can_show;

  // Lay out minimap on the right and adjust content rect
  if (this->minimap.enabled) {
    this->minimap.SetRect(this->full_rect);
    this->rect = this->full_rect;
    this->rect.w -= this->minimap.width_px; // content area shrinks
  } else {
    this->rect = this->full_rect;
  }
}

void Editor::Draw(GfxBuilder &gfx, ResourcePack &resources)
{
  if (this->table_view) {
    this->table_view->Draw(this->rect, gfx, resources);
  } else {
    view.scroll += (target_scroll - view.scroll) / 2.0f;

    // Compute view info with content rect
    auto vi = _EdGetViewInfo(*this);

    // Current-line background and text
    Rect cur = vi.CursorRect(resources, this->cursor_a);
    Rgba line_color = this->hl.GetOr(this->hl.Map("editor.current_line"), {0x323232FF}).color;
    gfx.AddRect(line_color, {vi.view_box.x, cur.y, vi.view_box.w, cur.h});
    this->cursor_rect = cur;

    vi.Draw(gfx, resources);

    // Minimap (only if enabled and document is tall enough)
    if (this->minimap.enabled) {
      F32 doc_h = vi.Height(resources);
      F32 view_h = vi.view_box.h;
      // Hide if document fits entirely
      if (doc_h > view_h + 1.0f) {
        this->minimap.Draw(gfx, resources, this->buffer, this->hl, doc_h, view_h, this->view.scroll);
      }
    }
  }
}

bool Editor::Event(SDL_Event &event, ResourcePack &res)
{
  switch (event.type) {
  // ... existing code ...
  case SDL_EVENT_MOUSE_MOTION: {
    // Minimap drag scroll
    if (this->minimap.enabled && this->minimap.dragging) {
      auto vi = _EdGetViewInfo(*this);
      F32 doc_h = vi.Height(res);
      F32 view_h = vi.view_box.h;
      F32 target{};
      if (this->minimap.HandleMouseMove(event.motion.x, event.motion.y, doc_h, view_h, target)) {
        this->target_scroll = target;
        return true;
      }
    }
    // ... existing code ...
    if (event.motion.state & SDL_BUTTON_LMASK && this->is_focused && !this->table_view) {
      auto vi = _EdGetViewInfo(*this);
      auto result = vi.Map(res, {event.motion.x, event.motion.y});
      this->cursor_a = result.cursor;
    }
    // ... existing code ...
    return true;
  }
  case SDL_EVENT_MOUSE_WHEEL:
    if (!is_hovered)
      return false;

    {
      target_scroll -= event.wheel.y * 100;
      if (target_scroll < 0) {
        target_scroll = 0;
      }
      auto vi = _EdGetViewInfo(*this);
      if (target_scroll > vi.Height(res)-vi.view_box.y) {
        target_scroll = vi.Height(res)-vi.view_box.y;
      }
    }
    return true;
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (this->minimap.dragging) {
      this->minimap.HandleMouseUp();
      return true;
    }
    if (!this->is_dragging)
      return false;

    this->is_dragging = false;
    return true;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
    // Minimap click-to-jump
    if (this->minimap.enabled) {
      auto vi = _EdGetViewInfo(*this);
      F32 doc_h = vi.Height(res);
      F32 view_h = vi.view_box.h;
      F32 target{};
      if (this->minimap.HandleMouseDown(event.button.x, event.button.y, doc_h, view_h, target)) {
        this->is_focused = true;
        this->target_scroll = target;
        return true;
      }
    }

    if (!is_hovered)
      return false;

    this->is_dragging = true;
    this->is_focused = true;
    if (event.button.button == SDL_BUTTON_LEFT) {
      auto vi = _EdGetViewInfo(*this);
      auto result = vi.Map(res, {event.button.x, event.button.y});
      cursor_a = result.cursor;
      cursor_b = cursor_a;
      enable_completions = false;
      return true;
    }
  }
  // ... existing code ...
  return false;
}
```
