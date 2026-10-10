#include "TableView.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Gfx/ResourcePack.hpp"
#include "UI/Theme.hpp"
#include <algorithm>
#include <cmath>

// A cell's text as one line: what's after a line break shows as "...".
static auto _OneLine(const std::string &value) -> std::string
{
  size_t nl = value.find('\n');
  return nl == std::string::npos ? value : value.substr(0, nl) + " ...";
}

auto TableView::ColWidth(I32 col) const -> F32
{
  return col >= 0 && col < (I32)this->col_w.size() ? this->col_w[col] : MIN_COL_W;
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
    for (I32 c = 0; c + 1 < (I32)this->col_x.size(); c++) {
      if (this->ColWidth(c) > 0 && std::fabs(cx - this->col_x[c + 1]) <= BORDER_GRAB) {
        return {.kind = TableHit::Kind::COLUMN_BORDER, .col = c};
      }
    }
    I32 col = this->ColAt(cx);
    return col < 0 ? TableHit{} : TableHit{.kind = TableHit::Kind::COLUMN, .col = col};
  }
  I32 row = this->FirstDataRow() + (I32)std::floor((p.y - o.y + this->scroll.y) / this->row_h);
  if (row >= this->index.RowCount()) return {};
  if (p.x < o.x) return {.kind = TableHit::Kind::ROW, .row = row};
  I32 col = this->ColAt(cx);
  return col < 0 ? TableHit{} : TableHit{.kind = TableHit::Kind::CELL, .row = row, .col = col};
}

auto TableView::Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void
{
  this->index.Sync(editor.buffer);
  if ((I32)this->row_measured.size() != this->index.RowCount()) this->row_measured.assign(this->index.RowCount(), false);
  this->viewport = view;
  {
    ScopedFontPhase render_phase(res, FontPhase::RENDER);
    this->row_h = GetTextSize(res, "font.ui", "Ag").y + PAD_Y * 2;
    std::string digits(std::to_string(std::max(this->index.RowCount(), 1)).size(), '9');
    this->gutter_w = GetTextSize(res, "font.ui", digits).x + PAD * 2;
  }

  I32 first_data = this->FirstDataRow();
  I32 data_rows = std::max(this->index.RowCount() - first_data, 0);
  Vector2f o = this->CellsOrigin();
  F32 cells_w = view.x + view.w - o.x, cells_h = view.y + view.h - o.y;
  I32 first = first_data + (I32)std::floor(this->scroll.y / this->row_h);
  I32 last = std::min(this->index.RowCount() - 1, first + (I32)std::ceil(cells_h / this->row_h));
  for (I32 r = first; r <= last; r++) this->Measure(editor, res, r);
  this->Layout();

  // Keep the table on screen: no scrolling past its edges.
  F32 content_w = this->col_x.empty() ? 0 : this->col_x.back();
  this->scroll.x = std::clamp(this->scroll.x, 0.0f, std::max(0.0f, content_w - cells_w));
  this->scroll.y = std::clamp(this->scroll.y, 0.0f, std::max(0.0f, data_rows * this->row_h - cells_h));
  first = first_data + (I32)std::floor(this->scroll.y / this->row_h);
  last = std::min(this->index.RowCount() - 1, first + (I32)std::ceil(cells_h / this->row_h));

  const Rgba grid = Th(0x555555FF), text = Th(0xEEEEEEFF), dim = Th(0x999999FF), strip = Th(0x2A2A2AFF);
  gfx.BeginClip(view);
  gfx.AddRect(strip, {view.x, view.y, view.w, this->row_h});
  gfx.AddRect(strip, {view.x, view.y, this->gutter_w, view.h});
  gfx.EndClip();

  // Cells and the column strip, one clip per column (clips don't nest).
  for (I32 c = 0; c < this->index.ColCount(); c++) {
    F32 w = this->ColWidth(c);
    if (w <= 0) continue;
    F32 x = o.x + this->col_x[c] - this->scroll.x;
    if (x + w < o.x || x > view.x + view.w) continue;
    F32 clip_x = std::max(x, o.x), clip_r = std::min(x + w, view.x + view.w);
    gfx.BeginClip({clip_x, view.y, clip_r - clip_x, this->row_h});
    gfx.AddRectLine(grid, {x, view.y, w, this->row_h});
    gfx.AddText("font.ui", std::to_string(c + 1), dim, {x + PAD, view.y + PAD_Y, 0, 0});
    gfx.EndClip();
    gfx.BeginClip({clip_x, o.y, clip_r - clip_x, cells_h});
    for (I32 r = first; r <= last; r++) {
      Rect cell = this->CellRect(r, c);
      gfx.AddRectLine(grid, cell);
      if (c < this->index.CellCount(r)) {
        gfx.AddText("font.ui", _OneLine(this->index.Cell(editor.buffer, r, c)), text, {cell.x + PAD, cell.y + PAD_Y, 0, 0});
      } else {
        gfx.AddRect(Th(0x00000040), cell);  // past a short row's end
      }
    }
    gfx.EndClip();
  }

  // Row numbers.
  gfx.BeginClip({view.x, o.y, this->gutter_w, cells_h});
  for (I32 r = first; r <= last; r++) {
    Rect cell = this->CellRect(r, 0);
    gfx.AddText("font.ui", std::to_string(r + 1), dim, {view.x + PAD, cell.y + PAD_Y, 0, 0});
  }
  gfx.EndClip();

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

auto TableView::Event(Editor &editor, SDL_Event &event, ResourcePack &/*res*/) -> bool
{
  (void)editor;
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
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
    if (!this->Contains({event.button.x, event.button.y})) return false;
    if (event.button.button == SDL_BUTTON_MIDDLE) {
      this->panning = true;
      return true;
    }
    return false;
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (event.button.button == SDL_BUTTON_MIDDLE) {
      this->panning = false;
      return true;
    }
    return false;
  case SDL_EVENT_MOUSE_MOTION:
    if (this->panning) {
      this->scroll.x -= event.motion.xrel;
      this->scroll.y -= event.motion.yrel;
      return true;
    }
    return false;
  default:
    return false;
  }
}
