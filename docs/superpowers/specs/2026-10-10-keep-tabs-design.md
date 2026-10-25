# Keep tabs: design

Date: 2026-10-10. Issue: #234. Status: approved in conversation, awaiting review of this document.

## Goal

Opening and saving a file must not change its tabs. Today every `\t` becomes 8 spaces the moment text enters a `Buffer`, so a Makefile breaks, tab-indented Go/C files get re-indented, and `.tsv` files lose their delimiters.

## Today

- `Buffer::Insert` (`src/TextEngine/Buffer.cpp`) calls `_BufInsert2(..., 8)`, which appends 8 spaces for each `\t`. Loading, pasting and typing all go through it, and saving writes the buffer back as it is.
- The editing side already produces tabs: for a file `DocDetect` finds tab-indented, the Tab key, auto-indent after `{` and Vim `>>` insert `"\t"`, which the buffer then expands.
- The text view (`TextViewInfo` in `src/TextEngine/TextEngine.cpp`) measures text by taking a buffer range as a string and calling `GetTextSize` or `TTF_MeasureString` on it: cursor and selection rects, highlight segments, wrapping, mapping a click to a cursor, ghost text, and the widest-line width. All of it assumes a character's width doesn't depend on where it is, which is false for a tab.
- The minimap (`src/TextEngine/Minimap.cpp`) places text at `column * MINIMAP_CHAR_WIDTH`.
- Up/Down keep the cursor's column number (`Buffer::MoveCursor`).
- `editor.tab_size` exists in the config (default 2, validated to 1–8) but nothing reads it.

## Decisions

1. **The buffer keeps `\t`.** `_BufInsert2` loses its `alignment` parameter and appends tabs like any other character. Columns stay counted in characters: a tab is one column for the cursor, selections, undo, search and LSP. (LSP positions on tab-indented files were off until now, because the server counted one character where the buffer had eight.)
2. **Tabs are expanded only for display.** Wherever buffer text is measured or drawn, each tab becomes spaces up to the next tab stop. Tab stops are counted in characters (visual columns), as other editors do.
3. **Tab width is `editor.tab_size`**, whose default goes from 2 to 4. The range stays 1–8.
4. **Up/Down keep the visual column**, so moving between a tab-indented line and a space-indented one doesn't jump sideways.
5. **Out of scope:** opening `.tsv` files as tables (a follow-up), visible tab markers, and converting between tabs and spaces.

## Components

### `Tabs` (new: `src/TextEngine/Tabs.{hpp,cpp}`)

Pure functions over one line's text. No SDL, no buffer. Characters are counted the way `Utf8` counts them (a byte that doesn't start a well-formed sequence is one character, per #241).

- `TabsVisualColumn(std::string_view line, I32 col, I32 tab_width) -> I32`: the visual column at which character `col` starts.
- `TabsColumnAtVisual(std::string_view line, I32 vcol, I32 tab_width) -> I32`: the character whose visual span contains `vcol`; the line's length if `vcol` is past its end.
- `TabsExpand(std::string_view text, I32 start_vcol, I32 tab_width) -> std::string`: `text` with each tab replaced by spaces up to the next tab stop, given that `text` starts at visual column `start_vcol`. Returns `text` unchanged when it has no tab.

The key property: expanded text has no tabs left, so measuring it in pieces gives the same total as measuring it whole. Every place that measures a piece of a line only needs the piece's starting visual column.

### Tab width setting

`ResourcePack` gets `I32 tab_width = 4`, next to `ligatures`, since both are settings for how text is laid out and every text view measurement already takes the pack. Each `RedactorWindow` sets it on its pack from `config.editor.tab_size` when it is created. The config is read once at startup and the Settings view has no control for `tab_size`, so nothing changes it while running; adding a control is out of scope.

### Text view (`TextEngine.cpp`)

Two internal helpers do all measuring of buffer text:

- the x offset of column `col` on line `l` from the line's start: `GetTextSize(TabsExpand(prefix, 0, tab_width))`;
- the text to draw or measure for a range on one line: `TabsExpand(range text, TabsVisualColumn(line, from), tab_width)`.

Users that move onto them:

- `MapCur2Scr`, `GetPretextSize`: cursor, selection, multi-cursor, bracket, diagnostic and symbol-highlight rects.
- `TxtDrawSeg` and the selected/unselected piece drawing in `Draw`: highlighted text.
- `BuildWrapRows`: row breaks measure expanded text. A tab stop on a continuation row is still counted from the start of the logical line.
- `MapPoint2Cur`, wrapped and unwrapped: a click's x is compared against the expanded prefix of each character.
- The ghost-text draw, which expands from the cursor's visual column.
- `GetMaxLineWidth` and `BufferLine::width`: measure the expanded line. The cache entries also record the tab width they were measured with, so a change re-measures.

### Editor

- `Editor::MoveCursor` with a vertical step converts the column to a visual column on the old line and back on the new one (`TabsVisualColumn` / `TabsColumnAtVisual`), for the primary cursor and extra cursors.
- `_EdTab` for space-indented files pads to the next multiple of the indent size, counted in visual columns.
- The minimap places segments and selections at visual columns.

## Testing

- `Tabs` unit tests: no tabs; leading tabs; a tab mid-word that moves less than a full width; a tab at a stop; non-zero `start_vcol`; multi-byte characters before a tab; `TabsColumnAtVisual` inside a tab, past the end, and as the inverse of `TabsVisualColumn`.
- `Buffer`: `Insert({0,0}, "a\tb")` then `GetRange(whole)` is `"a\tb"` (the repro in #234). Existing tests that insert tabs are checked for expecting the old expansion.
- Text view without a font (`GetTextSize` falls back to 8 px per character): `CursorRect` after `"\tx"`, `"ab\tx"` and a tab on a wrapped continuation row lands on the tab stop; `Map` of a point inside a tab's span returns that tab's column or the next one, splitting at the middle like other characters.
- Editor: Up/Down between `"\tfoo"` and `"        bar"` keeps the visual column; Tab in a space-indented file after a tab pads to the right stop.
- In the app under Xvfb: open a Makefile, type a character and delete it, save, `git diff` is empty; the tabs draw at 4 columns, and at 8 after setting `tab_size = 8` in the user config and restarting.
