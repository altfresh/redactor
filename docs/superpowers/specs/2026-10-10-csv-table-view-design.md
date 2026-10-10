# CSV table view: design

Date: 2026-10-10. Status: approved in conversation, awaiting review of this document.

## Goal

Make the table view a real way to work with CSV files: header row, hiding columns, selecting rows/columns/cells, resizing columns, editing cells, and moving rows by drag and drop. It serves two uses equally:

- **Editing CSV files** by hand. Every edit is written back into the file's text.
- **Working with large data** (CSV files and SQL results). It must stay fast on files of about 1 million rows / 100 MB.

## Today

- `TableView` (`src/TextEngine/TableView.cpp`, 86 lines) is read-only. `Editor::ToggleTableView` parses the whole buffer once with `ParseCsv`, measures and lays out every cell up front, and draws rectangles with `GfxBuilder`. Left-drag pans. Text edits made after toggling aren't reflected.
- `ParseCsv` (`src/Structures/StringTable.cpp`) splits on every `,` and `\n`. It has no quoted fields, no `""`, no line breaks inside quotes, and no `\r\n` (a `\r` stays in the last cell).
- `SqliteView` writes SQL result sets as CSV into a `[SQL] name` editor with `is_table = true` and turns the table view on.

## Decisions

1. **The text buffer is the source of truth.** Table actions become ordinary text edits, applied as one undo step each. Undo/redo, dirty state, saving, crash recovery, LSP and split panes keep working because they only see text.
2. **Untouched text is preserved exactly.** An action rewrites only the cells or rows it changes. A value is quoted only if it needs quoting.
3. **CSV is parsed per RFC 4180:** quoted fields, `""` inside quotes, line breaks inside quotes. The delimiter is detected: `,`, `\t` (also from a `.tsv` extension) or `;`. Line endings need nothing new: the editor already keeps only `\n` in the buffer and converts `\r\n` when it reads and writes the file (`DocConv`), so new rows get the file's line ending on save.
4. **Performance target:** a 1M-row / 100 MB file opens in table view in about 1 s (Release build) and scrolls at frame rate. Only visible rows are parsed, measured and drawn.
5. **View settings are remembered per file** (header on/off, hidden columns, column widths) in the project's session store. Nothing is written to the CSV.
6. **Selection actions:** copy (tab-separated), delete rows/columns (plus insert), clear cells, paste a block, hide columns.
7. **Read-only tables** (SQL results; any editor with `read_only`) get every viewing feature and no editing.
8. **Out of scope:** sorting, filtering, reordering columns by drag, formulas, type inference, and writing SQL results back to the database.

## Components

### `Csv` (new: `src/TextEngine/Csv.{hpp,cpp}`)

Pure functions over text. No buffer, no UI.

- `CsvDetectDelimiter(std::string_view sample, std::string_view filename) -> char`: `\t` for `.tsv`, otherwise whichever of `,` `\t` `;` appears most in the first line outside quotes (`,` when none do).
- `CsvParseRow(std::string_view text, char delimiter) -> CsvRow`: the row's cell values, each cell's byte range in `text`, and whether the row ends inside an open quote.
- `CsvQuote(std::string_view value, char delimiter) -> std::string`: quotes and escapes only when the value contains the delimiter, a quote, `\r` or `\n`.
- `CsvScanLine(std::string_view line, char delimiter, bool in_quote) -> CsvLineScan`: whether a line leaves a quoted field open, and how many delimiters it has outside quotes. The index is built from this.

`ParseCsv` is removed; the table view was its only user. `StringTable` stays, since `MdTableParser` uses it. `SqliteView` quotes its result CSV with `CsvQuote` instead of its own copy of that logic.

### `CsvIndex` (new)

The table, as read from an editor's `Buffer`.

- A row always starts at the beginning of a buffer line, so the index is "row *i* starts at line *L*" plus each row's cell count (8 bytes per row). It's built in one pass that tracks quote state.
- It answers row count, column count (the longest row), a cell's value, and a cell's buffer range.
- Cells are parsed only for rows being used, through a cache of a few hundred recently parsed rows.
- It's keyed on `Buffer::revision` and re-syncs when used after the text changed (see Data flow).
- An unclosed quote at the end of the file is reported as `malformed_from_line`; the rest of the file is that one cell.

### `CsvEdits` (new)

Table actions → text edits. Each function reads the index and returns `std::vector<LspTextEdit>`-shaped `{range, new_text}` edits; none touches the buffer.

- set cell; clear cells; paste block (grows the table when the block passes its edges)
- insert rows; delete rows; insert columns; delete columns
- move rows (a contiguous block to before row *k*)

A cell beyond a short row's end is set by appending the delimiters that row needs.

Above 10,000 affected rows, an action returns one replacement of the affected span instead of one edit per row. Rows are rebuilt from their original cell text, so unchanged cells keep their exact spelling and quoting.

### `TableView` (rewritten)

The view and controller. Owns:

- settings: `header` (bool), `hidden_columns`, `column_widths` (manual widths), plus a `settings_changed` flag
- scroll position, selection, drag state, and the cell editor

It draws only the visible rows with `GfxBuilder`, with a pinned column strip at the top and a pinned row-number column at the left. Input arrives through `Editor::Event`, as today. The cell editor reuses `TextInput::HandleEvent` for key handling and is drawn with `GfxBuilder` (`TextInput::Render` needs a `UiBuilder`).

It exposes `HitTest(point) -> {cell | column header | row number | column border | hidden-column marker | none}` for the right-click menu.

### Settings persistence

- Key `table:<path>` in `CrashRecovery::Get/SetSessionState`, value a small JSON object: `{"header": bool, "hidden": [col...], "widths": {"col": px...}}`.
- `CrashRecovery` lives in the app layer, so the editor controller loads the settings when a table view opens and saves them when `settings_changed` is set. `TableView` doesn't know about the store.
- Hidden columns or widths for columns that no longer exist are ignored. Without a project (no session store), settings aren't remembered. Renaming the file loses its settings (accepted).

### Factored out of `Editor`

`ApplyTextEdits`'s "apply a list of ranged edits as one undo step" becomes a helper used by both LSP edits and table actions.

## Data flow

### Opening

1. `CsvIndex` scans the buffer.
2. The controller loads `table:<path>`. Without stored settings, `header` is guessed: on if every non-empty cell of row 0 is non-numeric and, in some column, at least 80% of the sampled non-empty cells below row 0 parse as numbers.
3. Columns without a manual width are measured over the header plus a sample of about 200 rows (the first 100 and 100 evenly spaced), with the render font (`ScopedFontPhase(res, FontPhase::RENDER)`, as in `522f43d`). Columns grow, never shrink, as wider cells scroll into view.

### A table action

1. `TableView` calls a `CsvEdits` function, which returns edits.
2. The editor applies them as one undo step.
3. The buffer's revision changes; the index re-syncs on next use; the view redraws.
4. The action adjusts the selection: moved rows stay selected at their new position; deleted rows or columns collapse it.

### Re-syncing after any text change

Table actions, typing in the text view, undo, and agent or LSP edits all take this path.

- `Buffer` tracks how many lines at its start and at its end are unchanged since a mark that the index sets when it syncs. This composes over any number of edits: the unchanged prefix only shrinks to the lowest edited line, the unchanged suffix to the fewest lines after the highest edited line.
- The index re-scans only the changed span, extended to the next row start where the quote state agrees with the old index. It shifts the following row starts by the change in line count.
- Anything not covered by that tracking falls back to a full re-scan.

### Cell editing while the text changes underneath

The cell editor holds its own text. On commit, the cell's range is looked up again by row and column. If that cell no longer exists, the edit is dropped and the editor closes.

### Header

The header is a view setting only. Header cells are row 0 and can be edited. The header row can't be dragged, and rows can't be dropped above it.

## Interactions

### Layout

- **Column strip,** pinned at the top: the header row's values when the header is on, column numbers (`1`, `2`…) when it's off.
- **Row-number column,** pinned at the left: the handle for selecting and dragging rows.
- A hidden column leaves a thin marker in the strip between its neighbours. Clicking it shows the column again.

### Selection

An active cell plus one rectangular selection.

- Click a cell to select it. Shift+click or drag across cells to extend.
- Click a column in the strip to select the column; click a row number to select the row. Drag along either to select a range. Ctrl+A selects all.
- Right-click outside the selection first selects what was clicked.

### Keyboard

| Key | Action |
|---|---|
| Arrows, Home/End, PgUp/PgDn, Ctrl+Home/End | Move the active cell |
| Shift + any of the above | Extend the selection |
| Tab / Shift+Tab | Move right / left |
| Enter or F2 | Open the cell editor |
| A printable character | Open the cell editor with it replacing the cell's text |
| Delete | Clear the selected cells; delete whole selected rows or columns |
| Ctrl+C / Ctrl+V | Copy / paste (formats below) |
| Ctrl+Z / Ctrl+Y | The editor's undo / redo |
| Alt+Up / Alt+Down | Move the selected rows |

**Copy** writes the selection's visible cells (hidden columns are skipped) as tab-separated lines, quoting a value that contains a tab, a quote or a line break. **Paste** reads tab-separated text if the clipboard contains a tab, otherwise the file's own dialect. It writes the block starting at the active cell.

In the cell editor: Enter commits and moves down, Tab commits and moves right, Escape cancels, and Shift+Enter inserts a line break.

### Mouse

- The wheel scrolls; Shift+wheel scrolls horizontally; middle-drag pans. Left-drag no longer pans.
- **Moving rows:** press on the row number of a selected row and drag. A line shows where the rows will land, and the view auto-scrolls near its top and bottom edges.
- **Resizing:** drag a column's right border in the strip (resize cursor). Double-click the border to fit the widest cell in the header, the visible rows and the sample.

### Right-click menu

Replaces the editor's menu (`PutEditorContextMenu`) when the table view is on. `TargetEditorAt` currently skips table editors, so right-clicking a table opens no menu; it changes to make the pane active and open the menu without moving the text cursor.

- Copy, Paste, Clear
- Insert row above / below, Delete rows
- Insert column left / right, Delete columns
- Hide columns, Show all columns
- Fit column width
- First row is header (checkbox)

Read-only tables show only the items that don't change the text.

### Switching back to text

The text cursor goes to the start of the active cell.

## Malformed and unusual files

- **Unclosed quote:** the rest of the file is that one cell. A bar at the top of the table says "Unclosed quote at line N". Editing still works.
- **Short rows:** missing cells are drawn dimmed. Setting one appends the delimiters needed.
- **Long rows:** widen the table (the column count is the longest row's).
- **Mixed line endings:** handled by the editor's existing conversion; nothing table-specific.
- **Paste beyond the edges:** grows the table.

## Performance

- Opening: one pass over the lines. Target about 1 s for 1M rows / 100 MB in Release. The editor's own file load runs before the table view exists. It will be measured; if it's the bottleneck, that's reported rather than silently pulled into scope.
- Drawing: visible rows only, via the parsed-row cache.
- Memory: 8 bytes per row for the index (first line and cell count), about 8 MB for 1M rows.
- Undo: a large action's undo step holds the replaced span, up to the size of the file. Accepted.

## Testing

- **`Csv`:** delimiter detection; quotes, `""`, line breaks in quotes, empty fields, a trailing delimiter; quoting only when needed; parse then quote reproduces the input.
- **`CsvIndex`:** after random sequences of edits, the incrementally synced index equals a fresh full scan; files with multi-line fields; an unclosed quote.
- **`CsvEdits`:** for every action, input text + action → exact expected text, covering byte-for-byte preservation of untouched text, quoting only where needed, and a last line with and without a final line break. Undo restores the original exactly. The single-replacement path for large actions gives the same text as one edit per row.
- **`TableView`:** selection, keyboard handling and the cell editor, by feeding SDL events to an `Editor` as `tests/test_vim_keys.cpp` does.
- **Performance:** a generated 1M-row file; prints the open and post-edit sync times, with a generous limit.
- **In the app** (Xvfb, scratch HOME): row drag, resizing, cell editing, the right-click menu, and settings surviving a reopen.

## Delivery

Four stacked PRs. Each leaves the table view working:

1. `Csv` + `CsvIndex` + the virtualized, read-only view replacing the current one: correct parsing, large-file speed, the pinned strip and row numbers, scrolling. Includes the `Buffer` change tracking.
2. Selection, copy, header, hiding, resizing, and per-file settings.
3. Editing: the cell editor, clear, paste, and inserting and deleting rows and columns. Includes the shared "apply edits as one undo step" helper.
4. Moving rows by drag and with Alt+Up/Down.
