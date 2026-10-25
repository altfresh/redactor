# Sort Lines

Sorts the selected lines in ascending order.

## Usage

Select the lines, then run **Sort Lines: Sort Selection** from the command palette (Ctrl+Shift+P). It has no default shortcut. You can give it one in Keyboard Shortcuts.

Without a selection, it shows a warning and changes nothing.

## Details

- It sorts the selected text exactly. Select whole lines, or the first and last lines will be sorted as partial lines.
- The order is by byte value, so it's case-sensitive: uppercase letters come before lowercase (`B` before `a`), and digits before both.
- The whole sort is one undo step.

## How it works

It's an [Umka](https://github.com/vtereshkov/umka-lang) plugin (`main.um`). It reads the selection with `editor::getSelectionText()`, sorts the lines with Umka's built-in `sort()`, and writes them back with `editor::replaceSelection()`. Change `sort(lines, true)` to `sort(lines, false)` for descending order. The full host API is in `docs/UMKA_PLUGIN_API.md`.
