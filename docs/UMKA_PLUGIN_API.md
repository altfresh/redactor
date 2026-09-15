# Redactor IDE: Umka Plugin API Reference

Redactor embeds a real **Umka** (https://github.com/vtereshkov/umka-lang)
compiler and VM for authoring plugins and custom commands. A plugin's
`.um` script is compiled and run by the actual Umka interpreter — full
language support (variables, control flow, functions, structs, etc.), not
a restricted subset.

Each plugin script runs **sandboxed**: it cannot touch the real
filesystem or load native libraries. The only way a script can affect
Redactor or the outside world is through the host functions documented
below.

---

## 1. Plugin Directory Structure

Plugins are loaded automatically from:
- **Global**: `~/.config/redactor/plugins/<plugin-name>/`
- **Workspace**: `<workspace-root>/extensions/<plugin-name>/`

### Minimal Plugin Layout

```text
my-awesome-plugin/
├── plugin.toml         # Plugin manifest and command declarations
└── main.um             # Main script entry point (real Umka source — the
                         # ".um" extension is required, it's what Redactor's
                         # loader and syntax highlighting both key off)
```

### Manifest Schema (`plugin.toml`)

```toml
[plugin]
name = "my-awesome-plugin"
version = "1.0.0"
description = "Adds a custom command"
author = "Community"
main = "main.um"

[[commands]]
id = "myplugin.sayHello"
title = "My Plugin: Say Hello"
category = "My Plugin"
shortcut = "Ctrl+Shift+U"
entry = "sayHello"
```

`entry` names the Umka function this command calls. That function:
- Must take **no parameters** and return **nothing** — this is the only
  shape Redactor currently calls.
- Must be **exported**, i.e. declared with a trailing `*` on its name
  (`fn sayHello*() { ... }`) — Umka's convention for a publicly visible
  top-level identifier.

If `entry` is omitted, the command's `id` is used as the function name.

Umka only allows **one `import` clause per module**. To import more than
one host module, use the parenthesized form:

```umka
import (
  "commands.um"
  "editor.um"
)
```

(`import "commands.um"` followed by a second, separate `import "editor.um"`
line is a compile error, not two imports.)

---

## 2. Host API: `commands.um`

For logging and simple user-facing notifications:

```umka
import "commands.um"

fn logMessage*(message: str)
fn notifyInfo*(title: str, message: str)
fn notifyWarning*(title: str, message: str)
fn notifyError*(title: str, message: str)
```

| Function | Description |
| :--- | :--- |
| `commands::logMessage(message)` | Writes a line to Redactor's Doctor log panel. |
| `commands::notifyInfo(title, message)` | Logs an info-level entry. |
| `commands::notifyWarning(title, message)` | Logs a warning-level entry. |
| `commands::notifyError(title, message)` | Logs an error-level entry. |

There is currently no dedicated toast/popup UI for plugin notifications —
these surface in the Doctor log panel.

---

## 3. Host API: `editor.um`

Access to whichever buffer was focused in whichever window triggered the
command — reading it, and editing it through the same edit pipeline
Redactor's LSP formatting/code actions use (so mutations are undoable
with Ctrl+Z, like any other edit):

```umka
import "editor.um"

fn getText*(): str
fn getLineCount*(): int
fn getLine*(line: int): str
fn getCursorLine*(): int
fn getCursorCol*(): int
fn hasSelection*(): bool
fn getSelectionText*(): str
fn insertText*(line: int, col: int, text: str): bool
fn remove*(fromLine: int, fromCol: int, toLine: int, toCol: int): bool
fn replaceSelection*(text: str): bool
```

| Function | Description |
| :--- | :--- |
| `editor::getText()` | The whole buffer's text. |
| `editor::getLineCount()` | Number of lines. |
| `editor::getLine(line)` | One line's text (0-based); out-of-range returns `""`. |
| `editor::getCursorLine()` / `getCursorCol()` | The primary cursor position (0-based). |
| `editor::hasSelection()` | Whether there's a non-empty selection. |
| `editor::getSelectionText()` | The selected text, or `""` if none. |
| `editor::insertText(line, col, text)` | Inserts `text` at a position. One undo step. |
| `editor::remove(fromLine, fromCol, toLine, toCol)` | Deletes a range. One undo step. |
| `editor::replaceSelection(text)` | Replaces the current selection with `text`; no-op (returns `false`) if there's no selection. |

`insertText`/`remove`/`replaceSelection` return `true` if the edit was
applied, `false` if it was a no-op (no active editor, or —
`replaceSelection` only — no selection). Out-of-range line/column values
are clamped to the buffer rather than failing.

Cursor and selection reads are live: calling `insertText` and then
`getCursorLine()`/`getCursorCol()` in the same command sees the
post-edit cursor position, not the position from when the command
started.

If no editor was focused when the command ran (or the command wasn't
triggered from a window at all — e.g. run in a test), every function
returns its empty/zero/`false` value rather than failing.

---

## 4. Complete Example: Word Count Plugin

`extensions/word-count/plugin.toml`:

```toml
[plugin]
name = "word-count"
version = "1.0.0"
description = "Reports the focused buffer's line and character count"
author = "Community"
main = "main.um"

[[commands]]
id = "wordCount.report"
title = "Word Count: Report"
category = "Word Count"
entry = "report"
```

`extensions/word-count/main.um`:

```umka
import (
  "commands.um"
  "editor.um"
)

fn report*() {
  lines := editor::getLineCount()
  chars := len(editor::getText())
  commands::notifyInfo("Word Count",
    sprintf("%d lines, %d characters", lines, chars))
}
```

A mutation example, `extensions/uppercase-selection/main.um` (manifest
follows the same shape, with `entry = "uppercaseSelection"`):

```umka
import (
  "commands.um"
  "editor.um"
)

fn upper(s: str): str {
  result := ""
  for i := 0; i < len(s); i++ {
    c := s[i]
    if c >= 'a' && c <= 'z' {
      c = char(int(c) - 32)
    }
    result += c
  }
  return result
}

fn uppercaseSelection*() {
  if !editor::hasSelection() {
    commands::notifyWarning("Uppercase Selection", "Select some text first")
    return
  }
  text := editor::getSelectionText()
  editor::replaceSelection(upper(text))
}
```

---

## 5. Reloading Changes

Redactor polls loaded plugins' `.um` files roughly once a second
(`ExtHost::PollForChanges()`, called from `SDL_AppIterate`) and
recompiles and rebinds a plugin's commands when its file's mtime changes
— no restart needed. If the edited script fails to compile, the reload
is skipped and the previously working version keeps running; check the
Doctor log panel for the compile error.

---

## 6. Not Yet Implemented

The following are **not available yet** — do not build a plugin that
depends on them:

- **Moving the cursor / changing the selection.** `editor.um` can read
  and edit text (section 3), but nothing sets the cursor position or
  selection.
- **`ui` module / declarative dialogs** (`ui.Row`, `ui.Modal`,
  `ui.Button`, etc.). There is no Umka-facing widget API.

Both are planned; this document will be updated as they land.
