# Redactor IDE: JavaScript Plugin API Reference

JavaScript plugins run in an embedded QuickJS engine. Each script runs in its own context with the standard built-ins, console output goes to the log, and promise jobs (`then`, `async`/`await`) run to completion after each load or call. There is no file or network access and no `require` of files from disk. Each entry point is bounded in time, so a runaway script stops with an error instead of freezing the UI.

The host API is a global object, `redactor`, with one member per module:

- `redactor.commands`
- `redactor.editor`

Both are available once the host has installed them for the script. Function names match the Lua modules in `lua-api.md`, and the semantics are the same: lines and columns are 0-based, and with no focused editor every read returns its empty, zero or `false` value.

Passing a missing or non-integer argument where a number is expected throws a `TypeError`.

```js
function run() {
  const e = redactor.editor;
  redactor.commands.notifyInfo("Lines", String(e.getLineCount()));
}
```

---

## 1. `redactor.commands` API

- `redactor.commands.logMessage(message)`: writes to the Redactor log.
- `redactor.commands.notifyInfo(title, message)` / `notifyWarning(title, message)` / `notifyError(title, message)`: writes to the log and shows a toast.

---

## 2. `redactor.editor` API

Reads and edits the focused editor through the same edit pipeline as LSP formatting, so each change is one undo step.

| Function | Description |
| :--- | :--- |
| `getText() -> string` | The whole buffer. |
| `getLineCount() -> number` | Number of lines. |
| `getLine(line) -> string` | One line, without its line ending. |
| `getCursorLine() -> number` / `getCursorCol() -> number` | The cursor position (live: sees edits made earlier in the same call). |
| `hasSelection() -> boolean` | Whether there is a selection. |
| `getSelectionText() -> string` | The selected text, `""` if none. |
| `insertText(line, col, text) -> boolean` | Inserts `text`; `false` if it was a no-op. |
| `remove(fromLine, fromCol, toLine, toCol) -> boolean` | Deletes a range; `false` if it was a no-op. |
| `replaceSelection(text) -> boolean` | Replaces the selection; `false` if there is none. |
| `openFile(path)` | Opens a file in a new editor tab (an absolute path). |
| `newBuffer(content)` | Opens a new scratch buffer with `content`. |
| `openDiff(title, patch)` | Shows the unified diff `patch` in the built-in diff viewer, in a tab named `title`. |
| `openTable(title, csv) -> boolean` | Shows CSV data in an interactive table tab named `title`. Synonym: `open_table`. |
| `getFilePath() -> string` | File path of the active buffer (`""` if untitled or no active editor). |
| `getLanguage() -> string` | Language identifier of the active buffer (e.g. `"cpp"`, `"javascript"`, or `""`). |
| `isDirty() -> boolean` | Whether the buffer has unsaved changes. |
| `save() -> boolean` | Saves the active buffer to disk (`true` on success). |
| `setCursor(line, col) -> boolean` | Sets the cursor to `(line, col)` and clears the selection. |
| `setSelection(fromLine, fromCol, toLine, toCol) -> boolean` | Sets the selection anchor to `(fromLine, fromCol)` and the cursor to `(toLine, toCol)`. |
