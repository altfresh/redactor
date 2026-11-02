#pragma once

#include "Basics/Math.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/ContentView.hpp"
#include "TextEngine/CsvIndex.hpp"
#include "UI/Scrollbar.hpp"
#include "UI/TextInput.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct Editor;
struct ResourcePack;

// What a point in the table view is over.
struct TableHit
{
  enum class Kind { NONE, CORNER, CELL, COLUMN, ROW, COLUMN_BORDER, HIDDEN_MARKER, SORT, FILTER };
  Kind kind = Kind::NONE;
  I32 row = -1;  // CELL, ROW: the row as shown (see TableView::FileRow)
  I32 col = -1;  // CELL, COLUMN, COLUMN_BORDER, SORT, FILTER: the column; HIDDEN_MARKER: the first hidden one
};

// A CSV buffer shown as a table. The buffer stays the document: the view
// reads it through `index` and draws only the rows on screen.
//
// The rows below the header can be sorted by a column and filtered by text
// per column. Only the view changes: rows are addressed as shown (selection,
// hits, the active cell), FileRow maps them to the file's rows, and the row
// numbers keep showing each row's place in the file.
struct TableView : ContentView
{
  static constexpr ContentKind KIND = ContentKind::TABLE;
  TableView() : ContentView(KIND) {}

  static constexpr F32 PAD = 6;            // text inset, left and right
  static constexpr F32 PAD_Y = 4;          // text inset, top and bottom
  static constexpr F32 MIN_COL_W = 40;
  static constexpr F32 MAX_AUTO_W = 400;   // measured widths stop here; resizing doesn't
  static constexpr F32 BORDER_GRAB = 4;    // px either side of a column border
  static constexpr F32 SORT_W = 16;        // the sort arrow's spot at a header cell's right

  CsvIndex index;
  Vector2f scroll = {};        // pixels scrolled into the cells, never negative
  Rect viewport = {};          // the editor's rect at the last Draw
  Scrollbar vscrollbar;        // over the cells, laid out as they're drawn
  Scrollbar hscrollbar;
  F32 row_h = 24;
  F32 gutter_w = 40;           // the row-number column
  std::vector<F32> col_w;      // measured widths, grow only
  std::vector<F32> col_x;      // left edge of each column in the cells, plus the end
  std::vector<bool> row_measured;
  U64 measured_revision = 0;   // the buffer revision row_measured is for

  // Reads the editor's buffer: delimiter, index, first column widths.
  auto Open(Editor &editor, ResourcePack &res) -> void;
  auto Draw(Editor &editor, Rect viewport, GfxBuilder &gfx, ResourcePack &res) -> void override;
  // Input while the editor shows the table; true if it was used.
  auto Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool override;
  auto ShowsBuffer() const -> bool override { return true; }
  auto HitTest(Vector2f point) const -> TableHit;
  // Where a cell is on screen (as of the last Draw).
  auto CellRect(I32 row, I32 col) const -> Rect;
  auto Contains(Vector2f point) const -> bool;


  enum class SelMode { CELLS, ROWS, COLUMNS };
  enum class Drag { NONE, PAN, SELECT, RESIZE, MOVE_ROWS };
  struct Sel { I32 row0, col0, row1, col1; };  // inclusive

  SelMode sel_mode = SelMode::CELLS;
  I32 active_row = 0, active_col = 0;  // where keys act; one end of the selection
  I32 anchor_row = 0, anchor_col = 0;  // the other end
  Drag drag = Drag::NONE;

  auto Selection() const -> Sel;
  auto Select(I32 row, I32 col, bool extend) -> void;
  auto SelectRows(I32 row, bool extend) -> void;
  auto SelectColumns(I32 col, bool extend) -> void;
  auto DragSelectTo(Vector2f at) -> void;  // extends the selection drag to the point
  auto SelectAll() -> void;
  // Before the right-click menu opens: keeps the selection if the point is in
  // it, otherwise selects the cell, row or column there.
  auto SelectForMenu(Editor &editor, Vector2f point) -> void;
  auto MoveActive(I32 drow, I32 dcol, bool extend) -> void;
  auto EnsureVisible(I32 row, I32 col) -> void;
  auto CopyText(Editor &editor) -> std::string;
  // The text position of the active cell, for switching back to the text.
  auto ActiveCellCursor(Editor &editor) -> BufferCurs;
  auto LastRow() const -> I32 { return std::max(this->ShownRowCount() - 1, 0); }
  // The last row the active cell may be on: a header with nothing under it
  // still has a row to type into.
  auto MaxRow() const -> I32 { return std::max(this->LastRow(), this->FirstDataRow()); }
  auto LastCol() const -> I32 { return std::max(this->index.ColCount() - 1, 0); }

  // View settings, remembered per file (see EditorController::LoadTableSettings).
  bool header = false;                         // row 0 shows in the column strip
  std::vector<I32> hidden;                     // sorted column numbers
  std::vector<std::pair<I32, F32>> manual_w;   // widths set by hand, sorted by column
  bool settings_changed = false;               // for the controller to save
  I32 resize_col = -1;
  F32 resize_start_x = 0, resize_start_w = 0;

  auto FirstDataRow() const -> I32 { return this->header ? 1 : 0; }
  auto IsHidden(I32 col) const -> bool { return std::binary_search(this->hidden.begin(), this->hidden.end(), col); }
  auto ColWidth(I32 col) const -> F32;
  auto SetHeader(bool on) -> void;
  auto HideColumns(I32 first, I32 last) -> void;
  auto ShowAllColumns() -> void;
  auto ShowHiddenAt(I32 col) -> void;   // the hidden run starting at col
  auto SetColumnWidth(I32 col, F32 w) -> void;
  auto FitColumn(Editor &editor, ResourcePack &res, I32 col) -> void;
  // A header is likely: row 0 has no numbers, and some column is at least
  // 80% numbers below it (in a sample of up to 200 rows).
  static auto GuessHeader(CsvIndex &index, const Buffer &buffer) -> bool;
  // {"header":bool,"hidden":[col...],"widths":{"col":px...}} for the session store.
  auto SettingsJson() const -> std::string;
  auto LoadSettingsJson(std::string_view json) -> void;

  // The cell editor: its own copy of the text until committed.
  bool editing = false;
  TextInput edit_input;
  I32 edit_row = -1, edit_col = -1;   // as shown
  I32 edit_file_row = -1;
  I32 edit_row_count = 0;      // rows when the edit began
  std::string edit_row_text;   // its row's text then ("" for a row past the end)

  auto BeginEdit(Editor &editor, std::string text, bool replace) -> void;
  auto CommitEdit(Editor &editor) -> void;
  auto CancelEdit() -> void;
  auto ClearSelection(Editor &editor) -> void;
  // Whole rows or columns selected: deletes them; otherwise clears the cells.
  auto DeleteSelection(Editor &editor) -> void;
  auto Paste(Editor &editor, std::string_view text) -> void;
  auto InsertRows(Editor &editor, bool below) -> void;
  auto InsertColumns(Editor &editor, bool right) -> void;
  auto DeleteRows(Editor &editor) -> void;
  auto DeleteColumns(Editor &editor) -> void;
  // Hidden columns and set widths follow columns inserted (delta > 0) or
  // deleted (delta < 0) at `at`.
  auto ShiftColumnSettings(I32 at, I32 delta) -> void;
  auto LeaveHiddenColumn() -> void;
  // The selected rows (or the active one) to just before `before`.
  auto MoveSelectedRows(Editor &editor, I32 before) -> void;

  I32 drop_before = -1;     // while dragging rows: where they'd land
  Vector2f drag_from = {}, drag_at = {};
  bool drag_moved = false;  // past the 4 px that make a press a drag
  Vector2f hover = {-1, -1};  // the mouse, for the sort arrow under it

  // Sorting and filtering. Saved with the view settings.
  I32 sort_col = -1;                 // -1: the file's order
  bool sort_desc = false;
  bool filter_row = false;           // the filter row shows under the column strip
  std::vector<std::string> filters;  // per column; "" lets every row through
  I32 editing_filter = -1;           // the column whose filter takes typing
  TextInput filter_input;

  // Sorted or filtered: the rows below the header come from `shown_rows`.
  auto Reordered() const -> bool { return this->reordered; }
  auto ShownRowCount() const -> I32;
  // The file's row at a row as shown; past the shown rows, the rows that
  // would follow the file's last.
  auto FileRow(I32 row) const -> I32;
  // Re-reads the buffer if it changed, and re-sorts and re-filters with it.
  auto Sync(Editor &editor) -> void;
  // col -1: back to the file's order.
  auto SortBy(Editor &editor, I32 col, bool desc) -> void;
  // Ascending, descending, then the file's order; a new column starts ascending.
  auto CycleSort(Editor &editor, I32 col) -> void;
  auto SetFilter(Editor &editor, I32 col, std::string text) -> void;
  // Hiding the filter row clears the filters.
  auto ShowFilterRow(Editor &editor, bool on) -> void;
  auto BeginFilterEdit(I32 col) -> void;

private:
  bool reordered = false;
  std::vector<I32> shown_rows;     // the file's rows below the header, as shown, when reordered
  U64 shown_revision = 0;       // the buffer revision `shown_rows` is for
  bool shown_stale = true;      // the sort, a filter or the header changed

  auto Rebuild(Editor &editor) -> void;
  auto ClampSelection() -> void;
  // The selected rows as runs of consecutive file rows, first to last.
  auto FileRowRuns(I32 row0, I32 row1) const -> std::vector<std::pair<I32, I32>>;
  auto TopH() const -> F32 { return this->row_h * (this->filter_row ? 2 : 1); }
  auto Measure(Editor &editor, ResourcePack &res, I32 row) -> void;
  auto Layout() -> void;
  auto DropBeforeAt(F32 y) const -> I32;  // the row boundary nearest y
  auto ColAt(F32 x) const -> I32;  // x within the cells, scrolled; -1 past the last column
  auto CellsOrigin() const -> Vector2f { return {this->viewport.x + this->gutter_w, this->viewport.y + this->TopH()}; }
};
