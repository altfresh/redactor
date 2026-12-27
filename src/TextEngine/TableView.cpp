#include "TableView.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/CsvEdits.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Gfx/ResourcePack.hpp"
#include "UI/Theme.hpp"
#include "Basics/Clipboard.hpp"
#include "LSP/JsonWriter.hpp"
#include "cJSON.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>

// A cell's text as one line: what's after a line break shows as "...".
static auto _OneLine(const std::string &value) -> std::string
{
  size_t nl = value.find('\n');
  return nl == std::string::npos ? value : value.substr(0, nl) + " ...";
}

auto TableView::Open(Editor &editor, ResourcePack &res) -> void
{
  std::string sample;
  for (I32 l = 0; l < (I32)editor.buffer.lines.size() && sample.size() < 65536; l++) {
    sample += editor.buffer.lines[l].data;
    sample += '\n';
  }
  this->index.delimiter = CsvDetectDelimiter(sample, editor.file_target.filename);
  this->index.Sync(editor.buffer);

  // Widths from a sample: the first 100 rows and 100 spread over the rest.
  I32 rows = this->index.RowCount();
  for (I32 r = 0; r < std::min(rows, 100); r++) this->Measure(editor, res, r);
  if (rows > 100) {
    for (I32 i = 0; i < 100; i++) this->Measure(editor, res, 100 + (I32)((I64)(rows - 100) * i / 100));
  }
  // A guess, not a setting: set directly so it isn't saved.
  this->header = GuessHeader(this->index, editor.buffer);
  this->Select(this->FirstDataRow(), 0, false);
}

// Widens columns to fit a row's cells, once per row. Measured with the render
// font: Draw draws with it, and the layout phase's base size differs (522f43d).
auto TableView::Measure(Editor &editor, ResourcePack &res, I32 row) -> void
{
  if (row < 0 || row >= this->index.RowCount()) return;
  if ((I32)this->row_measured.size() < this->index.RowCount()) this->row_measured.resize(this->index.RowCount(), false);
  if (this->row_measured[row]) return;
  this->row_measured[row] = true;
  ScopedFontPhase render_phase(res, FontPhase::RENDER);
  const CsvIndexRow &r = this->index.Row(editor.buffer, row);
  if ((I32)this->col_w.size() < this->index.ColCount()) this->col_w.resize(this->index.ColCount(), MIN_COL_W);
  for (I32 c = 0; c < (I32)r.parsed.cells.size(); c++) {
    F32 w = GetTextSize(res, "font.ui", _OneLine(r.parsed.cells[c].value)).x + PAD * 2;
    this->col_w[c] = std::max(this->col_w[c], std::min(w, MAX_AUTO_W));
  }
}

auto TableView::Layout() -> void
{
  I32 cols = this->index.ColCount();
  if ((I32)this->col_w.size() < cols) this->col_w.resize(cols, MIN_COL_W);
  this->col_x.assign(cols + 1, 0);
  for (I32 c = 0; c < cols; c++) this->col_x[c + 1] = this->col_x[c] + this->ColWidth(c);
}

auto TableView::ColAt(F32 x) const -> I32
{
  if (x < 0 || this->col_x.size() < 2 || x >= this->col_x.back()) return -1;
  I32 c = (I32)(std::upper_bound(this->col_x.begin(), this->col_x.end(), x) - this->col_x.begin()) - 1;
  // Hidden columns are 0 wide: the visible one starting here is the last with this x.
  while (c + 1 < (I32)this->col_x.size() - 1 && this->col_x[c + 1] == this->col_x[c]) c++;
  return c;
}

auto TableView::CellRect(I32 row, I32 col) const -> Rect
{
  Vector2f o = this->CellsOrigin();
  F32 x = col < (I32)this->col_x.size() ? this->col_x[col] : 0;
  return {o.x + x - this->scroll.x, o.y + (row - this->FirstDataRow()) * this->row_h - this->scroll.y,
          this->ColWidth(col), this->row_h};
}

auto TableView::HitTest(Vector2f p) const -> TableHit
{
  const Rect &v = this->viewport;
  if (p.x < v.x || p.y < v.y || p.x >= v.x + v.w || p.y >= v.y + v.h) return {};
  Vector2f o = this->CellsOrigin();
  F32 cx = p.x - o.x + this->scroll.x;
  if (p.y < o.y) {
    if (p.x < o.x) return {.kind = TableHit::Kind::CORNER};
    if (p.y >= v.y + this->row_h) {  // the filter row
      I32 col = this->ColAt(cx);
      return col < 0 ? TableHit{} : TableHit{.kind = TableHit::Kind::FILTER, .col = col};
    }
    // A run of hidden columns leaves a marker at its place (upper half of the strip).
    if (p.y < v.y + this->row_h / 2) {
      for (I32 c = 0; c < this->index.ColCount(); c++) {
        if (!this->IsHidden(c) || (c > 0 && this->IsHidden(c - 1))) continue;
        if (std::fabs(cx - this->col_x[c]) <= BORDER_GRAB) return {.kind = TableHit::Kind::HIDDEN_MARKER, .col = c};
      }
    }
    for (I32 c = 0; c + 1 < (I32)this->col_x.size(); c++) {
      if (this->ColWidth(c) > 0 && std::fabs(cx - this->col_x[c + 1]) <= BORDER_GRAB) {
        return {.kind = TableHit::Kind::COLUMN_BORDER, .col = c};
      }
    }
    I32 col = this->ColAt(cx);
    if (col >= 0 && this->ColWidth(col) >= SORT_W * 2 && cx >= this->col_x[col + 1] - SORT_W) {
      return {.kind = TableHit::Kind::SORT, .col = col};
    }
    return col < 0 ? TableHit{} : TableHit{.kind = TableHit::Kind::COLUMN, .col = col};
  }
  I32 row = this->FirstDataRow() + (I32)std::floor((p.y - o.y + this->scroll.y) / this->row_h);
  if (row >= this->ShownRowCount()) return {};
  if (p.x < o.x) return {.kind = TableHit::Kind::ROW, .row = row};
  I32 col = this->ColAt(cx);
  return col < 0 ? TableHit{} : TableHit{.kind = TableHit::Kind::CELL, .row = row, .col = col};
}

auto TableView::Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void
{
  this->Sync(editor);
  // After any edit, visible rows are measured again: a longer value widens its column.
  if (this->measured_revision != editor.buffer.revision) {
    this->row_measured.assign(this->index.RowCount(), false);
    this->measured_revision = editor.buffer.revision;
  }
  this->viewport = view;
  {
    ScopedFontPhase render_phase(res, FontPhase::RENDER);
    this->row_h = GetTextSize(res, "font.ui", "Ag").y + PAD_Y * 2;
    std::string digits(std::to_string(std::max(this->index.RowCount(), 1)).size(), '9');
    this->gutter_w = GetTextSize(res, "font.ui", digits).x + PAD * 2;
  }

  I32 first_data = this->FirstDataRow();
  I32 data_rows = std::max(this->ShownRowCount() - first_data, 0);
  Vector2f o = this->CellsOrigin();
  F32 cells_w = view.x + view.w - o.x, cells_h = view.y + view.h - o.y;
  I32 first = first_data + (I32)std::floor(this->scroll.y / this->row_h);
  I32 last = std::min(this->ShownRowCount() - 1, first + (I32)std::ceil(cells_h / this->row_h));
  for (I32 r = first; r <= last; r++) this->Measure(editor, res, this->FileRow(r));
  this->Layout();

  // Dragging rows near the top or bottom edge scrolls.
  if (this->drag == Drag::MOVE_ROWS && this->drag_moved) {
    if (this->drag_at.y < o.y + this->row_h) this->scroll.y -= this->row_h / 3;
    if (this->drag_at.y > view.y + view.h - this->row_h) this->scroll.y += this->row_h / 3;
  }

  // Selecting past the top or bottom edge scrolls on its own, even with the
  // mouse held still, and extends the selection to the row under that edge.
  if (this->drag == Drag::SELECT) {
    if (this->drag_at.y < o.y + this->row_h) {
      this->scroll.y -= this->row_h / 3;
      this->DragSelectTo({this->drag_at.x, o.y + this->row_h / 2});
    } else if (this->drag_at.y > view.y + view.h - this->row_h) {
      this->scroll.y += this->row_h / 3;
      this->DragSelectTo({this->drag_at.x, view.y + view.h - this->row_h / 2});
    }
  }

  // Keep the table on screen: no scrolling past its edges.
  F32 content_w = this->col_x.empty() ? 0 : this->col_x.back();
  this->scroll.x = std::clamp(this->scroll.x, 0.0f, std::max(0.0f, content_w - cells_w));
  this->scroll.y = std::clamp(this->scroll.y, 0.0f, std::max(0.0f, data_rows * this->row_h - cells_h));
  first = first_data + (I32)std::floor(this->scroll.y / this->row_h);
  last = std::min(this->ShownRowCount() - 1, first + (I32)std::ceil(cells_h / this->row_h));

  const Rgba grid = Th(0x555555FF), text = Th(0xEEEEEEFF), dim = Th(0x999999FF), strip = Th(0x2A2A2AFF);
  gfx.BeginClip(view);
  gfx.AddRect(strip, {view.x, view.y, view.w, this->TopH()});
  gfx.AddRect(strip, {view.x, view.y, this->gutter_w, view.h});
  gfx.EndClip();

  // Cells and the column strip, one clip per column (clips don't nest).
  Sel sel = this->Selection();
  const Rgba sel_fill = Th(0x2B4E7E88), active_line = Th(0x5E9BFFFF);
  for (I32 c = 0; c < this->index.ColCount(); c++) {
    F32 w = this->ColWidth(c);
    if (w <= 0) continue;
    F32 x = o.x + this->col_x[c] - this->scroll.x;
    if (x + w < o.x || x > view.x + view.w) continue;
    F32 clip_x = std::max(x, o.x), clip_r = std::min(x + w, view.x + view.w);
    gfx.BeginClip({clip_x, view.y, clip_r - clip_x, this->row_h});
    if (this->sel_mode == SelMode::COLUMNS && c >= sel.col0 && c <= sel.col1) gfx.AddRect(sel_fill, {x, view.y, w, this->row_h});
    gfx.AddRectLine(grid, {x, view.y, w, this->row_h});
    std::string label = this->header ? _OneLine(this->index.Cell(editor.buffer, 0, c)) : std::to_string(c + 1);
    gfx.AddText("font.ui", label, this->header ? text : dim, {x + PAD, view.y + PAD_Y, 0, 0});
    // The sort arrow: on the sorted column, and dimmed on the one under the mouse.
    bool hovered = this->hover.y >= view.y && this->hover.y < view.y + this->row_h && this->hover.x >= o.x &&
                   this->ColAt(this->hover.x - o.x + this->scroll.x) == c;
    if (w >= SORT_W * 2 && (c == this->sort_col || hovered)) {
      F32 ax = x + w - SORT_W;
      gfx.AddRect(strip, {ax, view.y + 1, SORT_W - 1, this->row_h - 2});
      // A triangle from rects, so it doesn't depend on the font having arrows.
      const I32 size = 5;
      bool down = c == this->sort_col && this->sort_desc;
      F32 cx = ax + SORT_W / 2, top = view.y + (this->row_h - size) / 2;
      for (I32 i = 0; i < size; i++) {
        F32 half = (F32)(down ? size - 1 - i : i);
        gfx.AddRect(c == this->sort_col ? text : dim, {std::floor(cx - half), top + i, half * 2 + 1, 1});
      }
    }
    gfx.EndClip();
    if (this->filter_row) {
      F32 fy = view.y + this->row_h;
      bool editing_this = c == this->editing_filter;
      gfx.BeginClip({clip_x, fy, clip_r - clip_x, this->row_h});
      gfx.AddRectLine(editing_this ? active_line : grid, {x, fy, w, this->row_h});
      const std::string &filter = editing_this ? this->filter_input.buf : (c < (I32)this->filters.size() ? this->filters[c] : std::string());
      if (!filter.empty()) {
        gfx.AddText("font.ui", _OneLine(filter), text, {x + PAD, fy + PAD_Y, 0, 0});
      } else if (!editing_this) {
        gfx.AddText("font.ui", "filter", dim, {x + PAD, fy + PAD_Y, 0, 0});
      }
      if (editing_this) {
        ScopedFontPhase render_phase(res, FontPhase::RENDER);
        F32 cx = x + PAD + GetTextSize(res, "font.ui", filter.substr(0, this->filter_input.cursor)).x;
        gfx.AddRect(text, {cx, fy + PAD_Y, 1, this->row_h - PAD_Y * 2});
      }
      gfx.EndClip();
    }
    gfx.BeginClip({clip_x, o.y, clip_r - clip_x, cells_h});
    for (I32 r = first; r <= last; r++) {
      Rect cell = this->CellRect(r, c);
      I32 file_row = this->FileRow(r);
      if (r >= sel.row0 && r <= sel.row1 && c >= sel.col0 && c <= sel.col1) gfx.AddRect(sel_fill, cell);
      gfx.AddRectLine(grid, cell);
      if (r == this->active_row && c == this->active_col) gfx.AddRectLine(active_line, cell);
      if (c < this->index.CellCount(file_row)) {
        gfx.AddText("font.ui", _OneLine(this->index.Cell(editor.buffer, file_row, c)), text, {cell.x + PAD, cell.y + PAD_Y, 0, 0});
      } else {
        gfx.AddRect(Th(0x00000040), cell);  // past a short row's end
      }
    }
    gfx.EndClip();
  }

  for (I32 c = 0; c < this->index.ColCount(); c++) {
    if (!this->IsHidden(c) || (c > 0 && this->IsHidden(c - 1))) continue;
    F32 x = o.x + this->col_x[c] - this->scroll.x;
    if (x < o.x - BORDER_GRAB || x > view.x + view.w) continue;
    gfx.AddRect(Th(0x5E9BFFFF), {x - 2, view.y + 2, 4, this->row_h / 2 - 2});
  }

  // Row numbers.
  gfx.BeginClip({view.x, o.y, this->gutter_w, cells_h});
  for (I32 r = first; r <= last; r++) {
    Rect cell = this->CellRect(r, 0);
    if (this->sel_mode == SelMode::ROWS && r >= sel.row0 && r <= sel.row1) gfx.AddRect(sel_fill, {view.x, cell.y, this->gutter_w, cell.h});
    gfx.AddText("font.ui", std::to_string(this->FileRow(r) + 1), dim, {view.x + PAD, cell.y + PAD_Y, 0, 0});
  }
  gfx.EndClip();

  {
    ScopedFontPhase render_phase(res, FontPhase::RENDER);
    if (this->editing) {
      Rect cell = this->CellRect(this->edit_row, this->edit_col);
      cell.w = std::max(cell.w, GetTextSize(res, "font.ui", this->edit_input.buf).x + PAD * 2);
      gfx.BeginClip(view);
      gfx.AddRect(Th(0x1E1E1EFF), cell);
      gfx.AddRectLine(Th(0x5E9BFFFF), cell);
      std::string shown = this->edit_input.buf;
      for (char &ch : shown) if (ch == '\n') ch = ' ';
      gfx.AddText("font.ui", shown, Th(0xFFFFFFFF), {cell.x + PAD, cell.y + PAD_Y, 0, 0});
      F32 cx = cell.x + PAD + GetTextSize(res, "font.ui", shown.substr(0, this->edit_input.cursor)).x;
      gfx.AddRect(Th(0xFFFFFFFF), {cx, cell.y + PAD_Y, 1, this->row_h - PAD_Y * 2});
      gfx.EndClip();
    }
  }

  // Where dragged rows would land.
  if (this->drag == Drag::MOVE_ROWS && this->drag_moved) {
    this->drop_before = this->DropBeforeAt(this->drag_at.y);
    F32 y = o.y + (this->drop_before - this->FirstDataRow()) * this->row_h - this->scroll.y;
    gfx.BeginClip(view);
    gfx.AddRect(Th(0x5E9BFFFF), {view.x, y - 1, view.w, 2});
    gfx.EndClip();
  }

  // The scrollbars, over the cells.
  {
    Rect cells = {o.x, o.y, cells_w, cells_h};
    F32 max_y = std::max(0.0f, data_rows * this->row_h - cells_h), max_x = std::max(0.0f, content_w - cells_w);
    F32 thickness = ScrollbarThickness();
    this->vscrollbar.Place(cells, ScrollAxis::VERTICAL, cells_h, max_y, this->scroll.y, max_x > 0 ? thickness : 0);
    this->hscrollbar.Place(cells, ScrollAxis::HORIZONTAL, cells_w, max_x, this->scroll.x, max_y > 0 ? thickness : 0);
    gfx.BeginClip(view);
    this->vscrollbar.Draw(gfx);
    this->hscrollbar.Draw(gfx);
    gfx.EndClip();
  }

  // An unclosed quote swallows the rest of the file into one cell: say where.
  if (this->index.malformed_from_line >= 0) {
    Rect bar = {view.x, view.y + view.h - this->row_h, view.w, this->row_h};
    gfx.BeginClip(view);
    gfx.AddRect(Th(0x7A3B1EFF), bar);
    gfx.AddText("font.ui", "Unclosed quote at line " + std::to_string(this->index.malformed_from_line + 1),
                Th(0xFFFFFFFF), {bar.x + PAD, bar.y + PAD_Y, 0, 0});
    gfx.EndClip();
  }
}

// The window offers mouse events to every pane until one takes it: a table
// takes only those over it (and the rest of a drag it started).
auto TableView::Contains(Vector2f p) const -> bool
{
  const Rect &v = this->viewport;
  return p.x >= v.x && p.y >= v.y && p.x < v.x + v.w && p.y < v.y + v.h;
}

auto TableView::Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool
{
  this->Sync(editor);

  // The scrollbars first: a press on one, and the drag it starts.
  for (Scrollbar *bar : {&this->vscrollbar, &this->hscrollbar}) {
    F32 &scroll_along = bar == &this->vscrollbar ? this->scroll.y : this->scroll.x;
    F32 offset = 0;
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT &&
        bar->Press(event.button.x, event.button.y, &offset)) {
      if (this->editing) this->CommitEdit(editor);
      scroll_along = offset;
      return true;
    }
    if (event.type == SDL_EVENT_MOUSE_MOTION && bar->Dragging()) {
      scroll_along = bar->DragTo(event.motion.x, event.motion.y);
      return true;
    }
    if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && bar->Dragging()) {
      bar->Release();
      return true;
    }
  }

  if (event.type == SDL_EVENT_MOUSE_MOTION) {
    Vector2f at = {event.motion.x, event.motion.y};
    this->hover = this->Contains(at) ? at : Vector2f{-1, -1};
  }

  switch (event.type) {
  case SDL_EVENT_MOUSE_WHEEL: {
    if (!this->Contains({event.wheel.mouse_x, event.wheel.mouse_y})) return false;
    F32 wx = event.wheel.x, wy = event.wheel.y;
    if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) { wx = -wx; wy = -wy; }
    if (SDL_GetModState() & SDL_KMOD_SHIFT) std::swap(wx, wy);
    this->scroll.x += wx * this->row_h * 3;
    this->scroll.y -= wy * this->row_h * 3;
    return true;
  }
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    Vector2f at = {event.button.x, event.button.y};
    if (!this->Contains(at)) return false;
    editor.is_focused = true;  // as a click in the text view does
    if (this->editing) this->CommitEdit(editor);
    if (event.button.button == SDL_BUTTON_MIDDLE) {
      this->drag = Drag::PAN;
      return true;
    }
    TableHit hit = this->HitTest(at);
    bool shift = SDL_GetModState() & SDL_KMOD_SHIFT;
    if (hit.kind != TableHit::Kind::FILTER) this->editing_filter = -1;
    if (event.button.button == SDL_BUTTON_RIGHT) {
      this->SelectForMenu(editor, at);
      return false;  // the window opens the menu
    }
    if (event.button.button != SDL_BUTTON_LEFT) return false;
    this->drag_at = at;
    switch (hit.kind) {
    case TableHit::Kind::CELL: this->Select(hit.row, hit.col, shift); this->drag = Drag::SELECT; break;
    case TableHit::Kind::ROW: {
      Sel s = this->Selection();
      bool in_rows = this->sel_mode == SelMode::ROWS && hit.row >= s.row0 && hit.row <= s.row1;
      if (in_rows && !shift && !editor.read_only && !this->reordered) {
        this->drag = Drag::MOVE_ROWS;
        this->drag_from = this->drag_at = at;
        this->drag_moved = false;
        this->drop_before = -1;
      } else {
        this->SelectRows(hit.row, shift);
        this->drag = Drag::SELECT;
      }
      break;
    }
    case TableHit::Kind::COLUMN: this->SelectColumns(hit.col, shift); this->drag = Drag::SELECT; break;
    case TableHit::Kind::CORNER: this->SelectAll(); break;
    case TableHit::Kind::COLUMN_BORDER:
      if (event.button.clicks >= 2) {
        this->FitColumn(editor, res, hit.col);
      } else {
        this->drag = Drag::RESIZE;
        this->resize_col = hit.col;
        this->resize_start_x = at.x;
        this->resize_start_w = this->ColWidth(hit.col);
      }
      break;
    case TableHit::Kind::HIDDEN_MARKER: this->ShowHiddenAt(hit.col); break;
    case TableHit::Kind::SORT: this->CycleSort(editor, hit.col); break;
    case TableHit::Kind::FILTER: this->BeginFilterEdit(hit.col); break;
    default: break;
    }
    return hit.kind != TableHit::Kind::NONE;
  }
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (this->drag != Drag::NONE) {
      if (this->drag == Drag::RESIZE) this->settings_changed = true;
      if (this->drag == Drag::MOVE_ROWS) {
        if (this->drag_moved && this->drop_before >= 0) {
          this->MoveSelectedRows(editor, this->drop_before);
        } else {
          TableHit hit = this->HitTest({event.button.x, event.button.y});
          if (hit.kind == TableHit::Kind::ROW) this->SelectRows(hit.row, false);  // a click: just select
        }
        this->drop_before = -1;
      }
      this->drag = Drag::NONE;
      return true;
    }
    return false;
  case SDL_EVENT_MOUSE_MOTION: {
    if (this->drag == Drag::PAN) {
      this->scroll.x -= event.motion.xrel;
      this->scroll.y -= event.motion.yrel;
      return true;
    }
    if (this->drag == Drag::MOVE_ROWS) {
      this->drag_at = {event.motion.x, event.motion.y};
      F32 dx = this->drag_at.x - this->drag_from.x, dy = this->drag_at.y - this->drag_from.y;
      if (dx * dx + dy * dy > 16) this->drag_moved = true;
      if (this->drag_moved) this->drop_before = this->DropBeforeAt(this->drag_at.y);
      return true;
    }
    if (this->drag == Drag::RESIZE) {
      this->SetColumnWidth(this->resize_col, this->resize_start_w + event.motion.x - this->resize_start_x);
      return true;
    }
    if (this->drag == Drag::SELECT) {
      this->drag_at = {event.motion.x, event.motion.y};
      this->DragSelectTo(this->drag_at);
      return true;
    }
    return false;
  }
  case SDL_EVENT_KEY_DOWN: {
    if (!editor.is_focused) return false;
    bool shift = event.key.mod & SDL_KMOD_SHIFT, ctrl = event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI);
    bool editable = !editor.read_only;
    if (this->editing_filter >= 0) {
      I32 col = this->editing_filter;
      switch (event.key.key) {
      case SDLK_ESCAPE:
      case SDLK_RETURN:
      case SDLK_KP_ENTER:
        this->editing_filter = -1;
        return true;
      case SDLK_TAB: {
        I32 next = col;
        do next += shift ? -1 : 1; while (next >= 0 && next <= this->LastCol() && this->IsHidden(next));
        if (next >= 0 && next <= this->LastCol()) {
          this->BeginFilterEdit(next);
          this->EnsureVisible(this->active_row, next);
        }
        return true;
      }
      default:
        this->filter_input.HandleEvent(event);
        this->SetFilter(editor, col, this->filter_input.buf);
        return true;  // nothing else moves while typing into a filter
      }
    }
    if (this->editing) {
      switch (event.key.key) {
      case SDLK_ESCAPE: this->CancelEdit(); return true;
      case SDLK_RETURN:
      case SDLK_KP_ENTER:
        if (shift) {
          this->edit_input.buf.insert(this->edit_input.cursor, "\n");
          this->edit_input.cursor++;
          return true;
        }
        this->CommitEdit(editor);
        this->MoveActive(1, 0, false);
        return true;
      case SDLK_TAB:
        this->CommitEdit(editor);
        this->MoveActive(0, shift ? -1 : 1, false);
        return true;
      default:
        this->edit_input.HandleEvent(event);
        return true;
      }
    }
    I32 page = std::max(1, (I32)((this->viewport.h - this->TopH()) / this->row_h) - 1);
    switch (event.key.key) {
    case SDLK_UP:
      if (event.key.mod & SDL_KMOD_ALT) {
        Sel s = this->Selection();
        I32 top = this->sel_mode == SelMode::ROWS ? s.row0 : this->active_row;
        if (top > this->FirstDataRow() && !this->reordered) this->MoveSelectedRows(editor, top - 1);
        return true;
      }
      this->MoveActive(-1, 0, shift);
      return true;
    case SDLK_DOWN:
      if (event.key.mod & SDL_KMOD_ALT) {
        Sel s = this->Selection();
        I32 bottom = this->sel_mode == SelMode::ROWS ? s.row1 : this->active_row;
        if (bottom + 1 < this->index.RowCount() && !this->reordered) this->MoveSelectedRows(editor, bottom + 2);
        return true;
      }
      this->MoveActive(1, 0, shift);
      return true;
    case SDLK_LEFT: this->MoveActive(0, -1, shift); return true;
    case SDLK_RIGHT: this->MoveActive(0, 1, shift); return true;
    case SDLK_TAB: this->MoveActive(0, shift ? -1 : 1, false); return true;
    case SDLK_PAGEUP: this->MoveActive(-page, 0, shift); return true;
    case SDLK_PAGEDOWN: this->MoveActive(page, 0, shift); return true;
    case SDLK_HOME:
      if (ctrl) this->MoveActive(this->FirstDataRow() - this->active_row, -this->active_col, shift);
      else this->MoveActive(0, -this->active_col, shift);
      return true;
    case SDLK_END:
      if (ctrl) this->MoveActive(this->LastRow() - this->active_row, this->LastCol() - this->active_col, shift);
      else this->MoveActive(0, this->LastCol() - this->active_col, shift);
      return true;
    case SDLK_A:
      if (ctrl) { this->SelectAll(); return true; }
      return false;
    case SDLK_L:
      // Ctrl+Shift+L: into the active column's filter (the row shows if it was hidden).
      if (!ctrl || !shift) return false;
      this->BeginFilterEdit(this->active_col);
      this->EnsureVisible(this->active_row, this->active_col);
      return true;
    case SDLK_C:
      if (ctrl) { SDL_SetClipboardText(this->CopyText(editor).c_str()); return true; }
      return false;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_F2: this->BeginEdit(editor, "", false); return true;
    case SDLK_DELETE:
      if (editable) this->DeleteSelection(editor);
      return true;
    case SDLK_V:
      if (ctrl && editable) {
        std::string clip = Clipboard::GetText();
        if (!clip.empty()) {
          this->Paste(editor, clip);
        }
        return true;
      }
      return false;
    case SDLK_Z:
      if (ctrl) { (shift ? editor.Redo() : editor.Undo()); return true; }
      return false;
    case SDLK_Y:
      if (ctrl) { editor.Redo(); return true; }
      return false;
    default:
      return false;
    }
  }
  case SDL_EVENT_TEXT_INPUT:
    if (!editor.is_focused) return false;
    if (this->editing_filter >= 0) {
      this->filter_input.HandleEvent(event);
      this->SetFilter(editor, this->editing_filter, this->filter_input.buf);
    } else if (this->editing) {
      this->edit_input.HandleEvent(event);
    } else {
      this->BeginEdit(editor, event.text.text, true);
    }
    return true;
  default:
    return false;
  }
}

auto TableView::Selection() const -> Sel
{
  Sel s = {std::min(this->active_row, this->anchor_row), std::min(this->active_col, this->anchor_col),
           std::max(this->active_row, this->anchor_row), std::max(this->active_col, this->anchor_col)};
  if (this->sel_mode == SelMode::ROWS) { s.col0 = 0; s.col1 = this->LastCol(); }
  if (this->sel_mode == SelMode::COLUMNS) { s.row0 = this->FirstDataRow(); s.row1 = this->MaxRow(); }  // not the header
  return s;
}

auto TableView::Select(I32 row, I32 col, bool extend) -> void
{
  this->active_row = std::clamp(row, this->FirstDataRow(), this->MaxRow());
  this->active_col = std::clamp(col, 0, this->LastCol());
  if (!extend || this->sel_mode != SelMode::CELLS) {
    this->anchor_row = this->active_row;
    this->anchor_col = this->active_col;
  }
  this->sel_mode = SelMode::CELLS;
}

auto TableView::SelectRows(I32 row, bool extend) -> void
{
  this->active_row = std::clamp(row, this->FirstDataRow(), this->MaxRow());
  if (!extend || this->sel_mode != SelMode::ROWS) this->anchor_row = this->active_row;
  this->sel_mode = SelMode::ROWS;
}

auto TableView::SelectColumns(I32 col, bool extend) -> void
{
  this->active_col = std::clamp(col, 0, this->LastCol());
  if (!extend || this->sel_mode != SelMode::COLUMNS) this->anchor_col = this->active_col;
  this->sel_mode = SelMode::COLUMNS;
}

auto TableView::DragSelectTo(Vector2f at) -> void
{
  TableHit hit = this->HitTest(at);
  if (this->sel_mode == SelMode::CELLS && hit.kind == TableHit::Kind::CELL) this->Select(hit.row, hit.col, true);
  if (this->sel_mode == SelMode::ROWS && (hit.kind == TableHit::Kind::ROW || hit.kind == TableHit::Kind::CELL)) this->SelectRows(hit.row, true);
  if (this->sel_mode == SelMode::COLUMNS && (hit.kind == TableHit::Kind::COLUMN || hit.kind == TableHit::Kind::CELL)) this->SelectColumns(hit.col, true);
}

auto TableView::SelectAll() -> void
{
  this->sel_mode = SelMode::CELLS;
  this->anchor_row = this->FirstDataRow();
  this->anchor_col = 0;
  this->active_row = this->LastRow();
  this->active_col = this->LastCol();
}

auto TableView::MoveActive(I32 drow, I32 dcol, bool extend) -> void
{
  I32 col = this->active_col;
  for (I32 step = dcol > 0 ? 1 : -1, left = std::abs(dcol); left > 0;) {
    I32 next = col + step;
    while (next >= 0 && next <= this->LastCol() && this->IsHidden(next)) next += step;
    if (next < 0 || next > this->LastCol()) break;
    col = next;
    left--;
  }
  if (extend) {
    SelMode mode = this->sel_mode;
    this->active_row = std::clamp(this->active_row + drow, this->FirstDataRow(), this->MaxRow());
    this->active_col = col;
    this->sel_mode = mode;
  } else {
    this->Select(this->active_row + drow, col, false);
  }
  this->EnsureVisible(this->active_row, this->active_col);
}

auto TableView::EnsureVisible(I32 row, I32 col) -> void
{
  Vector2f o = this->CellsOrigin();
  F32 cells_w = this->viewport.x + this->viewport.w - o.x, cells_h = this->viewport.y + this->viewport.h - o.y;
  F32 y = (row - this->FirstDataRow()) * this->row_h;
  if (y < this->scroll.y) this->scroll.y = y;
  if (y + this->row_h > this->scroll.y + cells_h) this->scroll.y = y + this->row_h - cells_h;
  if (col < (I32)this->col_x.size() - 1) {
    F32 x = this->col_x[col], w = this->ColWidth(col);
    if (x < this->scroll.x) this->scroll.x = x;
    if (x + w > this->scroll.x + cells_w) this->scroll.x = x + w - cells_w;
  }
}

auto TableView::CopyText(Editor &editor) -> std::string
{
  this->Sync(editor);
  Sel s = this->Selection();
  std::string out;
  for (I32 r = s.row0; r <= s.row1 && r < this->ShownRowCount(); r++) {
    if (r > s.row0) out += '\n';
    bool first = true;
    for (I32 c = s.col0; c <= s.col1; c++) {
      if (this->IsHidden(c)) continue;
      if (!first) out += '\t';
      first = false;
      out += CsvQuote(this->index.Cell(editor.buffer, this->FileRow(r), c), '\t');
    }
  }
  return out;
}

auto TableView::ActiveCellCursor(Editor &editor) -> BufferCurs
{
  this->Sync(editor);
  if (this->index.RowCount() == 0) return {0, 0};
  I32 row = std::min(this->FileRow(std::min(this->active_row, this->LastRow())), this->index.RowCount() - 1);
  if (auto range = this->index.CellRange(editor.buffer, row, this->active_col)) return range->from;
  BufferRange whole = this->index.RowRange(editor.buffer, row);
  return whole.to;
}

static auto _IsNumber(const std::string &s) -> bool
{
  size_t b = s.find_first_not_of(" \t"), e = s.find_last_not_of(" \t");
  if (b == std::string::npos) return false;
  std::string t = s.substr(b, e - b + 1);
  char *end = nullptr;
  std::strtod(t.c_str(), &end);
  return end && *end == '\0';
}

auto TableView::GuessHeader(CsvIndex &index, const Buffer &buffer) -> bool
{
  if (index.RowCount() < 2) return false;
  for (const CsvCell &cell : index.Row(buffer, 0).parsed.cells) {
    if (_IsNumber(cell.value)) return false;
  }
  I32 last = std::min(index.RowCount() - 1, 200);
  for (I32 c = 0; c < index.ColCount(); c++) {
    I32 filled = 0, numeric = 0;
    for (I32 r = 1; r <= last; r++) {
      std::string v = index.Cell(buffer, r, c);
      if (v.empty()) continue;
      filled++;
      if (_IsNumber(v)) numeric++;
    }
    if (filled > 0 && numeric * 5 >= filled * 4) return true;
  }
  return false;
}

auto TableView::ColWidth(I32 col) const -> F32
{
  if (this->IsHidden(col)) return 0;
  auto it = std::lower_bound(this->manual_w.begin(), this->manual_w.end(), std::make_pair(col, 0.0f),
                             [](const auto &a, const auto &b) { return a.first < b.first; });
  if (it != this->manual_w.end() && it->first == col) return it->second;
  return col >= 0 && col < (I32)this->col_w.size() ? this->col_w[col] : MIN_COL_W;
}

auto TableView::SetHeader(bool on) -> void
{
  this->header = on;
  this->settings_changed = true;
  this->shown_stale = true;
  if (this->active_row < this->FirstDataRow()) this->Select(this->FirstDataRow(), this->active_col, false);
}

auto TableView::HideColumns(I32 first, I32 last) -> void
{
  for (I32 c = first; c <= last; c++) {
    if (!this->IsHidden(c)) this->hidden.insert(std::upper_bound(this->hidden.begin(), this->hidden.end(), c), c);
  }
  // Never all of them: keep the last one asked for.
  if ((I32)this->hidden.size() >= this->index.ColCount()) {
    this->hidden.erase(std::find(this->hidden.begin(), this->hidden.end(), last));
  }
  if (this->IsHidden(this->active_col)) this->MoveActive(0, 1, false);
  if (this->IsHidden(this->active_col)) this->MoveActive(0, -1, false);
  this->settings_changed = true;
}

auto TableView::ShowAllColumns() -> void
{
  this->hidden.clear();
  this->settings_changed = true;
}

auto TableView::ShowHiddenAt(I32 col) -> void
{
  while (this->IsHidden(col)) {
    this->hidden.erase(std::find(this->hidden.begin(), this->hidden.end(), col));
    col++;
  }
  this->settings_changed = true;
}

auto TableView::SetColumnWidth(I32 col, F32 w) -> void
{
  w = std::max(w, MIN_COL_W);
  auto it = std::lower_bound(this->manual_w.begin(), this->manual_w.end(), std::make_pair(col, 0.0f),
                             [](const auto &a, const auto &b) { return a.first < b.first; });
  if (it != this->manual_w.end() && it->first == col) it->second = w;
  else this->manual_w.insert(it, {col, w});
}

auto TableView::FitColumn(Editor &editor, ResourcePack &res, I32 col) -> void
{
  this->Sync(editor);
  ScopedFontPhase render_phase(res, FontPhase::RENDER);
  F32 w = MIN_COL_W;
  auto fit = [&](I32 r) { w = std::max(w, GetTextSize(res, "font.ui", _OneLine(this->index.Cell(editor.buffer, r, col))).x + PAD * 2); };
  I32 rows = this->index.RowCount();
  for (I32 r = 0; r < std::min(rows, 100); r++) fit(r);
  for (I32 i = 0; rows > 100 && i < 100; i++) fit(100 + (I32)((I64)(rows - 100) * i / 100));
  Vector2f o = this->CellsOrigin();
  I32 first = this->FirstDataRow() + (I32)(this->scroll.y / this->row_h);
  for (I32 r = first; r < this->ShownRowCount() && (r - first) * this->row_h < this->viewport.y + this->viewport.h - o.y; r++) fit(this->FileRow(r));
  this->SetColumnWidth(col, w);
  this->settings_changed = true;
}

auto TableView::SettingsJson() const -> std::string
{
  JsonDocument doc(cJSON_CreateObject());
  cJSON *root = doc.root;
  cJSON_AddBoolToObject(root, "header", this->header);
  cJSON *hidden_json = cJSON_AddArrayToObject(root, "hidden");
  for (I32 c : this->hidden) cJSON_AddItemToArray(hidden_json, cJSON_CreateNumber(c));
  cJSON *widths = cJSON_AddObjectToObject(root, "widths");
  for (const auto &[col, w] : this->manual_w) cJSON_AddNumberToObject(widths, std::to_string(col).c_str(), w);
  if (this->sort_col >= 0) {
    cJSON *sort = cJSON_AddObjectToObject(root, "sort");
    cJSON_AddNumberToObject(sort, "col", this->sort_col);
    cJSON_AddBoolToObject(sort, "desc", this->sort_desc);
  }
  if (!this->filters.empty()) {
    cJSON *filters_json = cJSON_AddObjectToObject(root, "filters");
    for (I32 c = 0; c < (I32)this->filters.size(); c++) {
      if (!this->filters[c].empty()) cJSON_AddStringToObject(filters_json, std::to_string(c).c_str(), this->filters[c].c_str());
    }
  }
  return JsonPrint(root).value_or("{}");
}

auto TableView::LoadSettingsJson(std::string_view json) -> void
{
  JsonDocument doc(cJSON_ParseWithLength(json.data(), json.size()));
  cJSON *root = doc.root;
  if (!root) return;
  if (cJSON *h = cJSON_GetObjectItem(root, "header"); cJSON_IsBool(h)) this->header = cJSON_IsTrue(h);
  this->hidden.clear();
  cJSON *item = nullptr;
  cJSON_ArrayForEach(item, cJSON_GetObjectItem(root, "hidden")) {
    if (cJSON_IsNumber(item)) this->hidden.push_back((I32)item->valuedouble);
  }
  std::sort(this->hidden.begin(), this->hidden.end());
  this->manual_w.clear();
  cJSON_ArrayForEach(item, cJSON_GetObjectItem(root, "widths")) {
    if (cJSON_IsNumber(item) && item->string) this->manual_w.push_back({std::atoi(item->string), (F32)item->valuedouble});
  }
  std::sort(this->manual_w.begin(), this->manual_w.end());
  this->sort_col = -1;
  this->sort_desc = false;
  if (cJSON *sort = cJSON_GetObjectItem(root, "sort")) {
    if (cJSON *col = cJSON_GetObjectItem(sort, "col"); cJSON_IsNumber(col) && col->valuedouble >= 0) {
      this->sort_col = (I32)col->valuedouble;
    }
    if (cJSON *desc = cJSON_GetObjectItem(sort, "desc"); cJSON_IsBool(desc)) {
      this->sort_desc = cJSON_IsTrue(desc);
    }
  }
  this->filters.clear();
  this->filter_row = false;
  // Only columns the file has: a stale or damaged key can't grow the vector.
  cJSON_ArrayForEach(item, cJSON_GetObjectItem(root, "filters")) {
    if (!cJSON_IsString(item) || !item->string || !item->valuestring[0]) continue;
    I32 col = std::atoi(item->string);
    if (col < 0 || col >= this->index.ColCount()) continue;
    if ((I32)this->filters.size() <= col) this->filters.resize(col + 1);
    this->filters[col] = item->valuestring;
    this->filter_row = true;
  }
  this->shown_stale = true;  // the header, sort, or filters may have changed
  // Columns the file no longer has are ignored where it matters: IsHidden and
  // ColWidth are only asked about columns below index.ColCount().
  if ((I32)this->hidden.size() >= this->index.ColCount() && this->index.ColCount() > 0) this->hidden.clear();
  if (this->active_row < this->FirstDataRow()) this->Select(this->FirstDataRow(), this->active_col, false);
  this->LeaveHiddenColumn();
  this->settings_changed = false;
}

auto TableView::SelectForMenu(Editor &editor, Vector2f point) -> void
{
  if (this->editing) this->CommitEdit(editor);  // the menu acts on the text as you see it
  // The menu acts on the selection: a click outside it selects what was clicked.
  TableHit hit = this->HitTest(point);
  Sel s = this->Selection();
  bool in_rows = hit.row >= s.row0 && hit.row <= s.row1, in_cols = hit.col >= s.col0 && hit.col <= s.col1;
  if (hit.kind == TableHit::Kind::CELL && !(in_rows && in_cols)) this->Select(hit.row, hit.col, false);
  if (hit.kind == TableHit::Kind::ROW && !(this->sel_mode == SelMode::ROWS && in_rows)) this->SelectRows(hit.row, false);
  if (hit.kind == TableHit::Kind::COLUMN && !(this->sel_mode == SelMode::COLUMNS && in_cols)) this->SelectColumns(hit.col, false);
}

auto TableView::BeginEdit(Editor &editor, std::string text, bool replace) -> void
{
  if (editor.read_only || this->index.RowCount() == 0) return;
  this->editing = true;
  this->edit_row = this->active_row;
  this->edit_col = this->active_col;
  this->edit_file_row = this->FileRow(this->active_row);
  this->edit_input.buf = replace ? std::move(text) : this->index.Cell(editor.buffer, this->edit_file_row, this->edit_col);
  // What the cell belongs to, to tell on commit whether the text moved under it.
  this->edit_row_count = this->index.RowCount();
  this->edit_row_text = this->edit_file_row < this->edit_row_count ? this->index.Row(editor.buffer, this->edit_file_row).text : "";
  this->edit_input.cursor = this->edit_input.buf.size();
  this->edit_input.sel_start = (size_t)-1;
  this->edit_input.focused = true;
  this->EnsureVisible(this->edit_row, this->edit_col);
}

auto TableView::CommitEdit(Editor &editor) -> void
{
  if (!this->editing) return;
  this->editing = false;
  this->Sync(editor);
  // The text may have changed underneath (undo, an agent, a reload): the edit
  // is written only if its row is still where it was, so it never lands on
  // another record.
  I32 row = this->edit_file_row;
  if (row < this->edit_row_count) {
    if (row >= this->index.RowCount()) return;
    if (this->index.Row(editor.buffer, row).text != this->edit_row_text) return;
  } else if (this->index.RowCount() != this->edit_row_count) {
    return;  // a new row past the end, and the rows changed meanwhile
  }
  if (this->index.Cell(editor.buffer, row, this->edit_col) == this->edit_input.buf) return;
  editor.ApplyEditsAsOneStep(CsvSetCell(this->index, editor.buffer, row, this->edit_col, this->edit_input.buf));
}

auto TableView::CancelEdit() -> void { this->editing = false; }

auto TableView::ClearSelection(Editor &editor) -> void
{
  this->Sync(editor);  // the text may have changed since the last frame
  Sel s = this->Selection();
  std::vector<LspTextEdit> edits;
  for (auto [first, last] : this->FileRowRuns(s.row0, s.row1)) {
    for (LspTextEdit &e : CsvClearCells(this->index, editor.buffer, {first, s.col0, last, s.col1})) edits.push_back(std::move(e));
  }
  editor.ApplyEditsAsOneStep(std::move(edits));
}

auto TableView::DeleteRows(Editor &editor) -> void
{
  this->Sync(editor);  // the text may have changed since the last frame
  Sel s = this->Selection();
  std::vector<LspTextEdit> edits;
  for (auto [first, last] : this->FileRowRuns(s.row0, s.row1)) {
    for (LspTextEdit &e : CsvDeleteRows(this->index, editor.buffer, first, last - first + 1)) edits.push_back(std::move(e));
  }
  editor.ApplyEditsAsOneStep(std::move(edits));
  this->Sync(editor);
  this->Select(s.row0, this->active_col, false);
}

auto TableView::DeleteColumns(Editor &editor) -> void
{
  this->Sync(editor);  // the text may have changed since the last frame
  Sel s = this->Selection();
  editor.ApplyEditsAsOneStep(CsvDeleteColumns(this->index, editor.buffer, s.col0, s.col1 - s.col0 + 1));
  this->Sync(editor);
  // Settings for columns after the deleted ones move left with them.
  this->ShiftColumnSettings(s.col0, -(s.col1 - s.col0 + 1));
  // As when loading settings: never every column hidden.
  if ((I32)this->hidden.size() >= this->index.ColCount()) this->hidden.clear();
  this->Select(this->active_row, s.col0, false);
  this->LeaveHiddenColumn();
}

auto TableView::DeleteSelection(Editor &editor) -> void
{
  if (this->sel_mode == SelMode::ROWS) this->DeleteRows(editor);
  else if (this->sel_mode == SelMode::COLUMNS) this->DeleteColumns(editor);
  else this->ClearSelection(editor);
}

auto TableView::Paste(Editor &editor, std::string_view text) -> void
{
  this->Sync(editor);  // the text may have changed since the last frame
  auto values = CsvParseClipboard(text, this->index.delimiter);
  if (values.empty()) return;
  Sel s = this->Selection();
  if (!this->reordered) {
    editor.ApplyEditsAsOneStep(CsvPasteBlock(this->index, editor.buffer, s.row0, s.col0, values));
    return;
  }
  // Row by row into the rows as shown; what goes past them, after the file's last row.
  std::vector<LspTextEdit> edits;
  std::vector<std::vector<std::string>> past_end;
  for (I32 i = 0; i < (I32)values.size(); i++) {
    I32 row = this->FileRow(s.row0 + i);
    if (row >= this->index.RowCount()) {
      past_end.push_back(values[i]);
      continue;
    }
    for (LspTextEdit &e : CsvPasteBlock(this->index, editor.buffer, row, s.col0, {values[i]})) edits.push_back(std::move(e));
  }
  if (!past_end.empty()) {
    for (LspTextEdit &e : CsvPasteBlock(this->index, editor.buffer, this->index.RowCount(), s.col0, past_end)) edits.push_back(std::move(e));
  }
  editor.ApplyEditsAsOneStep(std::move(edits));
}

auto TableView::InsertRows(Editor &editor, bool below) -> void
{
  if (this->reordered) return;  // no place in the file between rows as shown
  this->Sync(editor);  // the text may have changed since the last frame
  Sel s = this->Selection();
  I32 count = this->sel_mode == SelMode::ROWS ? s.row1 - s.row0 + 1 : 1;
  editor.ApplyEditsAsOneStep(CsvInsertRows(this->index, editor.buffer, below ? s.row1 + 1 : s.row0, count));
}

auto TableView::InsertColumns(Editor &editor, bool right) -> void
{
  this->Sync(editor);  // the text may have changed since the last frame
  Sel s = this->Selection();
  I32 count = this->sel_mode == SelMode::COLUMNS ? s.col1 - s.col0 + 1 : 1;
  I32 at = right ? s.col1 + 1 : s.col0;
  editor.ApplyEditsAsOneStep(CsvInsertColumns(this->index, editor.buffer, at, count));
  this->ShiftColumnSettings(at, count);
}

auto TableView::MoveSelectedRows(Editor &editor, I32 before) -> void
{
  if (editor.read_only || this->reordered) return;
  Sel s = this->Selection();
  I32 first = this->sel_mode == SelMode::ROWS ? s.row0 : this->active_row;
  I32 count = this->sel_mode == SelMode::ROWS ? s.row1 - s.row0 + 1 : 1;
  before = std::clamp(before, this->FirstDataRow(), this->index.RowCount());
  std::vector<LspTextEdit> edits = CsvMoveRows(this->index, editor.buffer, first, count, before);
  if (edits.empty()) return;
  editor.ApplyEditsAsOneStep(std::move(edits));
  this->Sync(editor);
  // The selection moves with the rows; in cell mode only the active row
  // moved, so the selection becomes it.
  I32 new_first = before < first ? before : before - count;
  this->active_row += new_first - first;
  if (this->sel_mode == SelMode::ROWS) this->anchor_row += new_first - first;
  else this->anchor_row = this->active_row;
  this->EnsureVisible(this->active_row, this->active_col);
}

auto TableView::DropBeforeAt(F32 y) const -> I32
{
  Vector2f o = this->CellsOrigin();
  I32 d = (I32)std::lround((y - o.y + this->scroll.y) / this->row_h);
  return std::clamp(this->FirstDataRow() + d, this->FirstDataRow(), this->index.RowCount());
}

auto TableView::ShiftColumnSettings(I32 at, I32 delta) -> void
{
  // Deleted columns (delta < 0) take their settings with them.
  auto moved = [&](I32 c) { return c < at ? c : c + delta; };
  auto gone = [&](I32 c) { return delta < 0 && c >= at && c < at - delta; };
  std::vector<I32> hidden_now;
  for (I32 c : this->hidden) if (!gone(c)) hidden_now.push_back(moved(c));
  this->hidden = hidden_now;
  std::vector<std::pair<I32, F32>> widths_now;
  for (const auto &[c, w] : this->manual_w) if (!gone(c)) widths_now.push_back({moved(c), w});
  this->manual_w = widths_now;
  this->settings_changed = true;
  // The sort and the filters are also saved.
  if (this->sort_col >= 0) this->sort_col = gone(this->sort_col) ? -1 : moved(this->sort_col);
  std::vector<std::string> filters_now;
  for (I32 c = 0; c < (I32)this->filters.size(); c++) {
    if (gone(c) || this->filters[c].empty()) continue;
    I32 to = moved(c);
    if ((I32)filters_now.size() <= to) filters_now.resize(to + 1);
    filters_now[to] = std::move(this->filters[c]);
  }
  this->filters = std::move(filters_now);
  this->editing_filter = -1;
  this->shown_stale = true;
}

auto TableView::LeaveHiddenColumn() -> void
{
  if (!this->IsHidden(this->active_col)) return;
  this->MoveActive(0, 1, false);
  if (this->IsHidden(this->active_col)) this->MoveActive(0, -1, false);
}

auto TableView::ShownRowCount() const -> I32
{
  if (!this->reordered) return this->index.RowCount();
  return this->FirstDataRow() + (I32)this->shown_rows.size();
}

auto TableView::FileRow(I32 row) const -> I32
{
  if (!this->reordered || row < this->FirstDataRow()) return row;
  I32 i = row - this->FirstDataRow();
  if (i < (I32)this->shown_rows.size()) return this->shown_rows[i];
  return this->index.RowCount() + i - (I32)this->shown_rows.size();
}

auto TableView::Sync(Editor &editor) -> void
{
  this->index.Sync(editor.buffer);
  // A sort or filter on a column the file no longer has does nothing, but is
  // kept: a column delete shifts it (ShiftColumnSettings) after this runs.
  bool sorted = this->sort_col >= 0 && this->sort_col < this->index.ColCount();
  bool filtered = false;
  for (I32 c = 0; c < std::min((I32)this->filters.size(), this->index.ColCount()); c++) filtered |= !this->filters[c].empty();
  if (!sorted && !filtered) {
    if (this->reordered) {
      this->reordered = false;
      this->shown_rows.clear();
      this->ClampSelection();
    }
    this->shown_stale = false;
    return;
  }
  if (this->reordered && !this->shown_stale && this->shown_revision == editor.buffer.revision) return;
  this->Rebuild(editor);
}

// Whether text contains needle, ignoring ASCII case; needle is lowercase.
static auto _ContainsIgnoringCase(std::string_view text, std::string_view needle) -> bool
{
  auto it = std::search(text.begin(), text.end(), needle.begin(), needle.end(),
                        [](char a, char b) { return std::tolower((unsigned char)a) == b; });
  return it != text.end();
}

auto TableView::Rebuild(Editor &editor) -> void
{
  std::vector<std::pair<I32, std::string>> needles;
  for (I32 c = 0; c < std::min((I32)this->filters.size(), this->index.ColCount()); c++) {
    if (this->filters[c].empty()) continue;
    std::string needle = this->filters[c];
    for (char &ch : needle) ch = (char)std::tolower((unsigned char)ch);
    needles.emplace_back(c, std::move(needle));
  }

  // Each row's key is worked out once: numbers compare as numbers (9 < 10),
  // text ignoring case, numbers come before text, and empty cells stay last
  // whichever way the column is sorted. Ties keep the file's order.
  bool sorted = this->sort_col >= 0 && this->sort_col < this->index.ColCount();
  enum Kind : U8 { NUMBER, TEXT, EMPTY };
  struct Entry { double number; U32 text; I32 row; Kind kind; };
  std::vector<Entry> entries;
  std::vector<std::string> texts;
  const Buffer &buffer = editor.buffer;
  for (I32 r = this->FirstDataRow(); r < this->index.RowCount(); r++) {
    // Parsed here rather than through the index, whose cache keeps only the rows on screen.
    std::string text;
    for (I32 l = this->index.RowFirstLine(r); l <= this->index.RowLastLine(r); l++) {
      if (l > this->index.RowFirstLine(r)) text += '\n';
      text += buffer.lines[l].data;
    }
    CsvRow row = CsvParseRow(text, this->index.delimiter);
    auto value = [&](I32 c) -> std::string_view { return c < (I32)row.cells.size() ? std::string_view(row.cells[c].value) : std::string_view(); };
    bool passes = true;
    for (const auto &[c, needle] : needles) passes = passes && _ContainsIgnoringCase(value(c), needle);
    if (!passes) continue;
    Entry entry = {0, 0, r, EMPTY};
    if (sorted) {
      std::string_view v = value(this->sort_col);
      size_t b = v.find_first_not_of(" \t");
      if (b != std::string_view::npos) {
        v = v.substr(b, v.find_last_not_of(" \t") - b + 1);
        auto [end, ec] = std::from_chars(v.data(), v.data() + v.size(), entry.number);
        if (ec == std::errc() && end == v.data() + v.size() && std::isfinite(entry.number)) {
          entry.kind = NUMBER;
        } else {
          entry.kind = TEXT;
          entry.text = (U32)texts.size();
          std::string &lower = texts.emplace_back(v);
          for (char &ch : lower) ch = (char)std::tolower((unsigned char)ch);
        }
      }
    }
    entries.push_back(entry);
  }
  if (sorted) {
    bool desc = this->sort_desc;
    std::stable_sort(entries.begin(), entries.end(), [&](const Entry &a, const Entry &b) {
      if ((a.kind == EMPTY) != (b.kind == EMPTY)) return b.kind == EMPTY;
      if (a.kind != b.kind) return desc ? a.kind > b.kind : a.kind < b.kind;
      if (a.kind == NUMBER) return desc ? a.number > b.number : a.number < b.number;
      if (a.kind == TEXT) return desc ? texts[a.text] > texts[b.text] : texts[a.text] < texts[b.text];
      return false;
    });
  }

  this->shown_rows.resize(entries.size());
  for (size_t i = 0; i < entries.size(); i++) this->shown_rows[i] = entries[i].row;
  this->reordered = true;
  this->shown_revision = editor.buffer.revision;
  this->shown_stale = false;
  this->ClampSelection();
}

auto TableView::ClampSelection() -> void
{
  this->active_row = std::clamp(this->active_row, this->FirstDataRow(), this->MaxRow());
  this->anchor_row = std::clamp(this->anchor_row, this->FirstDataRow(), this->MaxRow());
}

auto TableView::FileRowRuns(I32 row0, I32 row1) const -> std::vector<std::pair<I32, I32>>
{
  std::vector<I32> rows;
  for (I32 r = row0; r <= row1; r++) {
    I32 f = this->FileRow(r);
    if (f >= 0 && f < this->index.RowCount()) rows.push_back(f);
  }
  std::sort(rows.begin(), rows.end());
  std::vector<std::pair<I32, I32>> runs;
  for (I32 f : rows) {
    if (!runs.empty() && runs.back().second + 1 == f) runs.back().second = f;
    else runs.push_back({f, f});
  }
  return runs;
}

auto TableView::SortBy(Editor &editor, I32 col, bool desc) -> void
{
  if (this->editing) this->CommitEdit(editor);
  this->sort_col = col >= 0 && col < this->index.ColCount() ? col : -1;
  this->sort_desc = desc;
  this->settings_changed = true;
  this->shown_stale = true;
  this->Sync(editor);
}

auto TableView::CycleSort(Editor &editor, I32 col) -> void
{
  if (col != this->sort_col) this->SortBy(editor, col, false);
  else if (!this->sort_desc) this->SortBy(editor, col, true);
  else this->SortBy(editor, -1, false);
}

auto TableView::SetFilter(Editor &editor, I32 col, std::string text) -> void
{
  if (col < 0 || col >= this->index.ColCount()) return;
  if ((I32)this->filters.size() <= col) this->filters.resize(col + 1);
  if (this->filters[col] == text) return;
  if (this->editing) this->CommitEdit(editor);
  this->filters[col] = std::move(text);
  this->settings_changed = true;
  this->shown_stale = true;
  this->Sync(editor);
}

auto TableView::ShowFilterRow(Editor &editor, bool on) -> void
{
  this->filter_row = on;
  if (on) return;
  this->editing_filter = -1;
  this->filters.clear();
  this->settings_changed = true;
  this->shown_stale = true;
  this->Sync(editor);
}

auto TableView::BeginFilterEdit(I32 col) -> void
{
  this->filter_row = true;
  this->editing_filter = col;
  this->filter_input.buf = col < (I32)this->filters.size() ? this->filters[col] : "";
  this->filter_input.cursor = this->filter_input.buf.size();
  this->filter_input.sel_start = (size_t)-1;
  this->filter_input.focused = true;
}
