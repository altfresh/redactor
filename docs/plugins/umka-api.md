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

Plugins are loaded automatically from an `extensions/` directory next
to wherever Redactor was launched (i.e. `extensions/<plugin-name>/`
relative to the process's working directory at startup — typically the
project folder you ran `redactor` from). There's currently no separate
global plugin directory (e.g. under `~/.config/`) — every plugin has to
live in that one `extensions/` folder.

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
fn openFile*(path: str)
fn newBuffer*(content: str)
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
| `editor::openFile(path)` | Opens a file at the given absolute path in a new editor tab. |
| `editor::newBuffer(content)` | Opens a new scratch buffer initialized with `content`. |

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

## 4. Host API: `ui.um`

Builds a small widget tree and shows it as a modal dialog. Widgets are
built through a handle-based builder — each `newXxx()` call returns an
`int` handle, and `addChild` attaches one built widget to a container —
rather than passed as a tree literal, since Umka has no convenient way
to hand a recursive struct built by the host back to itself.

```umka
import "ui.um"

fn newText*(content: str): int
fn newButton*(id: str, label: str): int
fn newTextInput*(id: str, placeholder: str, value: str): int
fn newGap*(width: real, height: real): int
fn newSpacer*(): int
fn newRow*(): int
fn newColumn*(): int
fn newModal*(id: str): int
fn addChild*(parent: int, child: int)
fn showModal*(modal: int, onResult: str): bool
fn closeModal*()
```

| Function | Description |
| :--- | :--- |
| `ui::newText(content)` | A static text label. |
| `ui::newButton(id, label)` | A clickable button. |
| `ui::newTextInput(id, placeholder, value)` | Displays a value/placeholder — **not interactive** (see limitations below). |
| `ui::newGap(width, height)` | Fixed pixel spacing. |
| `ui::newSpacer()` | Elastic space that pushes siblings apart. |
| `ui::newRow()` / `ui::newColumn()` | A container laying its children out horizontally/vertically. |
| `ui::newModal(id)` | A styled container meant to be the top-level widget passed to `showModal`. |
| `ui::addChild(parent, child)` | Appends `child` to `parent`'s children. No-op if either handle is invalid or `parent` isn't a container. |
| `ui::showModal(modal, onResult)` | Displays `modal` over the window that ran this command. Returns `false` (no-op) if there's no window context (e.g. run outside a real editor window, as in a test). |
| `ui::closeModal()` | Dismisses whichever plugin modal is currently open, if any. |

Handles are only valid for the command invocation that created them —
don't stash one and reuse it on a later command run.

**Handling the result.** When the user clicks a button, the modal closes
and Redactor calls the exported function named by `onResult` with the
clicked button's id and label:

```umka
fn onResult*(widgetId: str, value: str) { ... }
```

`onResult` must take exactly two `str` parameters — a mismatched
signature fails safely (logged, no call made) rather than corrupting
memory. It runs with the same `editor.um`/`ui.um` context a normal
command does, so it can read/edit the buffer or call `showModal` again
(e.g. to present a second step) as long as its own command
still owns a live window.

**Example** — a delete confirmation dialog,
`extensions/confirm-delete/main.um`:

```umka
import (
  "commands.um"
  "ui.um"
)

fn confirmDelete*() {
  modal := ui::newModal("confirmDelete")
  ui::addChild(modal, ui::newText("Delete this file? This cannot be undone."))
  row := ui::newRow()
  ui::addChild(row, ui::newButton("yes", "Delete"))
  ui::addChild(row, ui::newGap(8.0, 0.0))
  ui::addChild(row, ui::newButton("no", "Cancel"))
  ui::addChild(modal, row)
  ui::showModal(modal, "onDeleteResult")
}

fn onDeleteResult*(widgetId: str, label: str) {
  if widgetId == "yes" {
    commands::notifyInfo("Confirm Delete", "Deleted (not really — this is a demo)")
  } else {
    commands::notifyInfo("Confirm Delete", "Cancelled")
  }
}
```

**Current limitations:**
- Only one plugin modal can be open at a time (per window).
- Clicking *any* button closes the modal, then calls `onResult` — there's
  no way to keep it open across a click. Build a multi-step flow by
  calling `showModal` again from `onResult`.
- `newTextInput` is display-only — there's no keyboard/typing support
  yet, so `on_change`-style callbacks aren't available.
- Dialogs auto-size to their content; there's no way to set an explicit
  width/height.

---

## 5. Complete Example: Word Count Plugin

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

## 6. Reloading Changes

Redactor polls loaded plugins' `.um` files roughly once a second
(`ExtHost::PollForChanges()`, called from `SDL_AppIterate`) and
recompiles and rebinds a plugin's commands when its file's mtime changes
— no restart needed. If the edited script fails to compile, the reload
is skipped and the previously working version keeps running; check the
Doctor log panel for the compile error.

---

## 7. Not Yet Implemented

The following are **not available yet** — do not build a plugin that
depends on them:

- **Moving the cursor / changing the selection.** `editor.um` can read
  and edit text (section 3), but nothing sets the cursor position or
  selection.
- **Interactive text input, multi-step dialogs without a round-trip, and
  sized/styled dialogs.** See the limitations listed under `ui.um`
  (section 4).

This document will be updated as they land.
