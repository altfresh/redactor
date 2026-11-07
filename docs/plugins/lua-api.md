# Redactor IDE: Lua Plugin API Reference

Redactor embeds Lua 5.4 for authoring lightweight plugins and custom commands. A plugin's `.lua` script runs in an embedded, sandboxed Lua interpreter with bounded execution time per entry point.

Each plugin script runs **sandboxed**: dangerous libraries like `io` and `debug` are closed, `os` is limited to time/clock utilities, and loading native libraries is blocked. Scripts interact with Redactor through standard host modules: `redactor.commands`, `redactor.editor`, `redactor.ui`, and `redactor.git`.

---

## 1. Plugin Directory Structure

Plugins live in `extensions/<plugin-name>/`:

```text
my-lua-plugin/
├── plugin.toml         # Plugin manifest and command declarations
└── main.lua            # Main script entry point (".lua" extension required)
```

### Manifest Schema (`plugin.toml`)

```toml
[plugin]
name = "my-lua-plugin"
version = "1.0.0"
description = "A Lua plugin"
author = "Community"
main = "main.lua"
permissions = ["git"]   # required permissions, e.g. ["git", "github", "storage", "tasks", "sqlite"]; "tasks" and "sqlite" also ask the user at first use

[[commands]]
id = "mylua.run"
title = "My Lua: Run"
category = "My Lua"
shortcut = "Ctrl+Alt+R"   # a shortcut takes precedence over the editor's own keys, so pick a free one
entry = "run"
```

In `main.lua`, exported functions can be declared globally or returned in a table:

```lua
local M = {}

function M.run()
  local commands = require("redactor.commands")
  commands.notifyInfo("Hello", "Hello from Lua plugin!")
end

return M
```

---

## 2. Host Modules

Modules can be required using either `redactor.<name>` or `<name>`:

- `require("redactor.commands")` (or `require("commands")`)
- `require("redactor.editor")` (or `require("editor")`)
- `require("redactor.workspace")` (or `require("workspace")`)
- `require("redactor.window")` (or `require("window")`)
- `require("redactor.ui")` (or `require("ui")`)
- `require("redactor.panel")` (or `require("panel")`)
- `require("redactor.git")` (or `require("git")`)
- `require("redactor.github")` (or `require("github")`)
- `require("redactor.diagnostics")` (or `require("diagnostics")`)
- `require("redactor.storage")` (or `require("storage")`)
- `require("redactor.config")` (or `require("config")`)
- `require("redactor.tasks")` (or `require("tasks")`)
- `require("redactor.decorations")` (or `require("decorations")`)
- `require("redactor.events")` (or `require("events")`)
- `require("redactor.sqlite")` (or `require("sqlite")`)

---

### Editor autocomplete (LuaLS)

The `docs/plugins/types/redactor/` folder has LuaLS type definitions for every `redactor.*` module
below. Add the folder to `workspace.library` (see `docs/plugins/types/README.md`) to get completion
and signature help in your editor.

## 3. `redactor.commands` API

```lua
local commands = require("redactor.commands")
```

- `commands.logMessage(title, message)`: writes to the Redactor log.
- `commands.notifyInfo(title, message)` / `commands.notifyWarning(title, message)` / `commands.notifyError(title, message)`: shows a toast.

---

## 4. `redactor.editor` API

Reads and edits the focused editor, through the same edit pipeline LSP formatting uses, so every change is one undo step. Lines and columns are 0-based and out-of-range values are clamped. With no focused editor (or no window, as in a test) every function returns its empty/zero/`false` value.

```lua
local editor = require("redactor.editor")
```

| Function | Description |
| :--- | :--- |
| `editor.getText() -> string` | The whole buffer. |
| `editor.getLineCount() -> integer` | Number of lines. |
| `editor.getLine(line) -> string` | One line, without its line ending. |
| `editor.getCursorLine() -> integer` / `editor.getCursorCol() -> integer` | The cursor position (live: sees edits made earlier in the same command). |
| `editor.hasSelection() -> boolean` | Whether there is a selection. |
| `editor.getSelectionText() -> string` | The selected text, `""` if none. |
| `editor.insertText(line, col, text) -> boolean` | Inserts `text`; `false` if it was a no-op. |
| `editor.remove(fromLine, fromCol, toLine, toCol) -> boolean` | Deletes a range; `false` if it was a no-op. |
| `editor.replaceSelection(text) -> boolean` | Replaces the selection; `false` if there is none. |
| `editor.openFile(path)` | Opens a file in a new editor tab (an absolute path). |
| `editor.newBuffer(content)` | Opens a new scratch buffer with `content`. |
| `editor.openDiff(title, patch)` | Shows the unified diff `patch` in the built-in diff viewer, in a tab named `title` (opening the same title again updates that tab). Text that isn't a parseable diff is shown line by line. |
| `editor.openTable(title, csv) -> boolean` | Shows tabular data from a CSV string in an interactive `TableView` tab named `title` (reopening with the same title updates that tab). Synonym: `open_table`. Returns `true` on success. |
| `editor.getFilePath() -> string` | File path of the active buffer (`""` if untitled or no active editor). |
| `editor.getLanguage() -> string` | Language identifier of the active buffer (e.g. `"cpp"`, `"python"`, `"lua"`, or `""`). |
| `editor.isDirty() -> boolean` | Whether the buffer has unsaved changes. |
| `editor.save() -> boolean` | Saves the active buffer to disk (`true` on success). |
| `editor.setCursor(line, col) -> boolean` | Sets the cursor position to `(line, col)` and clears selection. |
| `editor.setSelection(fromLine, fromCol, toLine, toCol) -> boolean` | Sets selection anchor to `(fromLine, fromCol)` and cursor to `(toLine, toCol)`. |

---

## 5. `redactor.ui` API

Builds a small widget tree and shows it as a modal. Each `newXxx()` returns an integer handle, and `addChild` attaches one built widget to a container. Handles are only valid for the command that created them: don't keep one for a later run.

```lua
local ui = require("redactor.ui")
```

| Function | Description |
| :--- | :--- |
| `ui.newText(content) -> handle` | A static text label (handle-based). |
| `ui.newButton(id, label) -> handle` | A clickable button (handle-based). |
| `ui.newTextInput(id, placeholder, value) -> handle` | A single-line text input with cursor, selection and keyboard support. |
| `ui.getInputText(id) -> string` | The current text of the input with that `id` in the open modal. `ui.getText` is an alias. |
| `ui.setInputText(id, value) -> boolean` | Sets an input's text and cursor. `ui.setText` is an alias. |
| `ui.newGap(width, height) -> handle` | Fixed spacing, in pixels. |
| `ui.newSpacer() -> handle` | Elastic space that pushes siblings apart. |
| `ui.newRow() -> handle` / `ui.newColumn() -> handle` | A container laying its children out horizontally / vertically. |
| `ui.newModal(id) -> handle` | A styled container meant to be passed to `showModal`. |
| `ui.addChild(parent, child)` | Appends `child` to `parent`. No-op if either handle is invalid or `parent` isn't a container. |
| `ui.text(content_or_table) -> table` | Declarative text widget. |
| `ui.markdown(source, opts?) -> table` | Declarative markdown: headings, emphasis, lists, code and quotes are drawn as text (quotes are indented, without a bar). It wraps to the width of the sidebar panel it is in. Links are shown in the accent color but are not clickable, and code is one color (no syntax highlighting). An image alone in its paragraph (`![alt](path)`) is drawn from its file, shrunk to fit; `opts.base` is the folder relative image paths are in (without it only absolute paths and `file://` URLs show). Web images aren't fetched: they, and images that can't be loaded, show as their alt text. Panels only. |
| `ui.button(label_or_id, [label], [onClick]) -> table` | Declarative button with optional inline closure callback. |
| `ui.row(children_or_table) -> table` | Declarative horizontal container. |
| `ui.column(children_or_table) -> table` | Declarative vertical container. `ui.col` is an alias. |
| `ui.textInput(id_or_table, [placeholder], [value], [onChange]) -> table` | Declarative text input with optional `onChange` closure callback. |
| `ui.gap(width, height) -> table` | Declarative fixed spacing. |
| `ui.spacer([flex]) -> table` | Declarative elastic spacing. |
| `ui.modal(table) -> table` | Declarative modal container. |
| `ui.showModal(modal_or_table, [onResult]) -> boolean` | Shows a modal dialog from a declarative table or legacy handle. |
| `ui.closeModal()` | Closes the open plugin modal, if any. |
| `ui.getZoom(target) -> number` | The zoom factor of `"filetree"`, `"terminal"`, `"editor"`, `"sidebar"` or `"global"` (default `"global"`). |
| `ui.setZoom(target, factor) -> boolean` | Sets it (clamped to 0.25-4.0). `ui.zoomIn` / `ui.zoomOut` change it by 0.1, `ui.zoomReset` sets 1.0. |

### Declarative UI Tables and Closures

Instead of building widget trees with handles and string-named dispatch, you can declare your UI hierarchy using nested Lua tables and first-class closure callbacks:

```lua
local ui = require("redactor.ui")

ui.showModal({
  title = "Confirm Delete",
  children = {
    ui.text("Delete this file?"),
    ui.button("Delete", function()
      deleteFile()
      ui.closeModal()
    end),
    ui.button("Cancel", function()
      ui.closeModal()
    end)
  }
})
```

You can also pass buttons and inputs with inline callbacks in panels using `panel.setRoot`:

```lua
panel.setRoot({
  ui.text("Quick Actions"),
  ui.button("Run Build", function() startBuild() end),
  ui.textInput("filter", "Filter items...", "", function(id, text)
    applyFilter(text)
  end)
})
```

The button form also takes a separate id, so the callback can tell buttons apart without matching on their label:

```lua
ui.button("confirm_delete", "Confirm", function(id, label)
  -- id == "confirm_delete", label == "Confirm"
  deleteFile()
end)
```

**Callback arguments.**

| Widget | Callback | Arguments |
|---|---|---|
| `ui.button` | `onClick` | `(id, label)` |
| `ui.textInput` | `onChange` | `(id, text)`, on every edit |

**Lifetime.** A closure stays alive while the widget that holds it is part of the open modal or panel. Redrawing replaces the closures with the new ones, and unloading the plugin releases all of them. A closure that raises an error is logged and skipped; the other widgets keep working.

**Legacy string dispatch.** For backward compatibility, `ui.showModal(handle, "onResult")` continues to work. When the user clicks a button the modal closes and Redactor calls `onResult(widgetId, label)`:

```lua
function onResult(widgetId, label) ... end
```

Text inputs also work in sidebar panels (next section).

---

## 6. Sidebar panels and `redactor.panel`

A panel is a view in the sidebar's activity bar, with a button of its own. Declare one in the manifest, exactly as for Umka plugins:

```toml
[[panels]]
id = "board"
title = "Board"
render = "renderBoard"
icon = "kanban"   # optional
```

`icon` picks the activity bar button's icon from the editor's built-in set; without it the panel gets the generic `panel` icon. Names: `outline`, `debugger`, `agent`, `pull_request`, `roadmap`, `panel`, `kanban`, `issues`, `preview`, `lessons`, `git`, `sqlite`, `search`, `file_tree`, `term`, `extensions`, `home`, `settings`.

The `render` function (a global function, or one returned in the module table) runs each time the panel comes on screen, after each click on it, and after any plugin command runs. Only the panel on screen is rendered. It builds a widget tree with `redactor.ui` and hands the root to `redactor.panel`:

```lua
local ui = require("redactor.ui")
local panel = require("redactor.panel")

function renderBoard(panelId)
  local root = ui.newColumn()
  ui.addChild(root, ui.newTextInput("note", "Type a note (Enter to add)", ""))
  ui.addChild(root, ui.newButton("clear", "Clear"))
  panel.setRoot(root)   -- false if there is no panel being rendered
end

function onPanelEvent(panelId, eventId)
  if eventId == "clear" then
    -- the button with id "clear" was clicked
  elseif eventId == "submit:note" then
    local text = ui.getInputText("note")
    ui.setInputText("note", "")
  end
end
```

- `panel.setRoot(handle) -> boolean` makes the widget the panel's root. A panel that never calls it shows nothing.
- A click on a button calls `onPanelEvent(panelId, buttonId)`. Pressing Enter in a text input calls it with `"submit:" .. inputId`, so it can't be mistaken for a button with the same id.
- `ui.getInputText(id)` and `ui.setInputText(id, value)` work inside `render`, `onPanelEvent`, and a `onGitResult` handler (they find the panel of the running plugin).
- Events run after the frame, not inside the drawing code, so `onPanelEvent` can change the view safely.

---

## 7. `redactor.git` API

The `redactor.git` module gives plugins the ability to query and control the Git repository of the current project asynchronously.

### Permission Requirement

To use Git operations, the plugin manifest must declare:

```toml
permissions = ["git"]
```

The first time a plugin asks for Git access in a session, Redactor will prompt the user for consent. If granted, operations proceed; if refused, calls finish with an error callback.

### Asynchronous Results (`onGitResult`)

Git operations are executed asynchronously on a background worker thread. When the operation completes, Redactor invokes `onGitResult(kind, reqId, payload)` on the main thread:

```lua
function onGitResult(kind, reqId, payload)
  -- kind: "status", "branches", "commits", "stashes", "diff", "stage",
  --       "unstage", "discard", "commit", "denied", "error", etc.
  -- reqId: the integer identifier passed when initiating the request
  -- payload: serialized data or message
end
```

### Functions

- `git.available() -> boolean`
  Returns `true` if the Git service is available.

- `git.permitted() -> boolean`
  Returns `true` if the plugin has `"git"` permission in its manifest and has not been denied by the user.

- `git.getStatus(reqId: integer) -> boolean`
  Requests repository status. Result delivers `kind = "status"`.

- `git.getBranches(reqId: integer) -> boolean`
  Requests local branches list. Result delivers `kind = "branches"`.

- `git.getCommits(reqId: integer [, maxCount: integer, ref: string]) -> boolean`
  Requests commit log history. Defaults: `maxCount = 20`, `ref = "HEAD"`. Result delivers `kind = "commits"`.

- `git.getStashes(reqId: integer) -> boolean`
  Requests stash list. Result delivers `kind = "stashes"`.

- `git.getDiff(reqId: integer, path: string [, staged: boolean]) -> boolean`
  Requests diff for a file. `staged` defaults to `false`. Result delivers `kind = "diff"`.

- `git.stageFile(reqId: integer, path: string) -> boolean`
  Stages a file. Result delivers `kind = "stage"`.

- `git.unstageFile(reqId: integer, path: string) -> boolean`
  Unstages a file. Result delivers `kind = "unstage"`.

- `git.discardFile(reqId: integer, path: string) -> boolean`
  Discards uncommitted changes to a file. Result delivers `kind = "discard"`.

- `git.showCommit(reqId: integer, hash: string) -> boolean`
  Shows commit diff for a given commit hash. Result delivers `kind = "diff"`.

- `git.getFileHistory(reqId: integer, path: string [, maxCount: integer]) -> boolean`
  Commits that touched a repo-relative file, newest first (`maxCount` defaults to 20). Result delivers `kind = "file_history"`, in the same lines as `"commits"`.

- `git.showCommitFile(reqId: integer, hash: string, path: string) -> boolean`
  The diff of one file in one commit. Result delivers `kind = "diff"`.

- `git.openFile(path: string) -> boolean`
  Opens a repo-relative file in the editor now (no `onGitResult` call). Returns `false` if the plugin isn't allowed Git, the path is absolute or contains `..`, or there is no repository.

- `git.openConflict(path: string) -> boolean`
  Like `openFile`, and jumps to the file's first change or conflict.

- `git.activeFile() -> string`
  The repo-relative path (forward slashes) of the active editor's file, or `""` if there is none (no real file, a diff, or a file outside the repository). Cheap: safe to call while rendering a panel.

- `onGitChanged()` (optional, no arguments)
  Called on the main thread when the window's git state changes: branch, ahead/behind, or the set of changed files. Only for a plugin the user allowed Git.

- `git.stageAll(reqId: integer) -> boolean`
  Stages all unstaged changes. Result delivers `kind = "stage_all"`.

- `git.commit(reqId: integer, message: string) -> boolean`
  Creates a commit with the staged changes. Result delivers `kind = "commit"`.

- `git.switchBranch(reqId: integer, branch: string) -> boolean`
  Switches the working directory to `branch`. Result delivers `kind = "switch_branch"`.

- `git.createBranch(reqId: integer, branch: string) -> boolean`
  Creates and checks out a new branch. Result delivers `kind = "create_branch"`.

- `git.stash(reqId: integer [, message: string]) -> boolean`
  Stashes dirty changes. Result delivers `kind = "stash"`.

- `git.stashPop(reqId: integer [, stashRef: string]) -> boolean`
  Pops a stash entry (e.g. `"stash@{0}"`). Result delivers `kind = "stash_pop"`.

- `git.stashDrop(reqId: integer [, stashRef: string]) -> boolean`
  Drops a stash entry. Result delivers `kind = "stash_drop"`.

- `git.fetch(reqId: integer [, remote: string]) -> boolean`
  Fetches updates from remote (e.g. `"origin"`). Result delivers `kind = "fetch"`.

- `git.pull(reqId: integer [, remote: string, branch: string]) -> boolean`
  Pulls commits from remote. Result delivers `kind = "pull"`.

- `git.push(reqId: integer [, remote: string, branch: string, setUpstream: boolean]) -> boolean`
  Pushes commits to remote. Result delivers `kind = "push"`.

### Parsers

Convenience parsers turn the tab-separated Git payloads into Lua tables. They skip empty lines and lines with too few columns, and a number that doesn't parse is 0. Umka (`git::parseStatus` etc. in `umka-api.md`) and JavaScript (`redactor.git.parseStatus` etc. in `js-api.md`) call the same parsers.

- `git.parseStatus(payload: string) -> table`
  Returns:
  ```lua
  {
    branch = "main",
    ahead = 0,
    behind = 0,
    upstream = "origin/main",
    files = {
      { staged = false, state = "modified", path = "src/main.cpp" },
      ...
    }
  }
  ```
  `branch`, `ahead`, `behind` and `upstream` are `nil` when the payload has no `branch` line.

- `git.parseBranches(payload: string) -> table`
  Returns:
  ```lua
  {
    current = "main",
    branches = { "main", "dev" }
  }
  ```
  `current` is `nil` when the payload has no `current` line.

- `git.parseCommits(payload: string) -> table`
  Returns array of commit records (also reads a `"file_history"` payload):
  ```lua
  {
    { hash = "...", shortHash = "...", author = "...", date = "...", summary = "..." },
    ...
  }
  ```
  Each record also has `short_hash`, the same value as `shortHash`.

- `git.parseStashes(payload: string) -> table`
  Returns array of stash records:
  ```lua
  {
    { index = "stash@{0}", date = "...", message = "..." },
    ...
  }
  ```

---

## 8. `redactor.github` API

Reads the open GitHub pull requests and issues of the project's repository, or asks for the commands that would merge a stack. The host runs `gh` asynchronously on a background worker thread with arguments built by the host.

### Permission Requirement

To use GitHub operations, the plugin manifest must declare:

```toml
permissions = ["github"]
```

The first time a plugin asks for GitHub access in a session, Redactor prompts the user for consent.

### Asynchronous Results (`onGithubResult`)

Results arrive as a call to `onGithubResult(kind, reqId, payload)`:

```lua
function onGithubResult(kind, reqId, payload)
  -- kind: "pulls", "issues", "plan", "error", or "denied"
  -- reqId: integer passed when initiating the request
  -- payload: serialized data or message
end
```

### Functions

| Function | Description |
| :--- | :--- |
| `github.available() -> boolean` | Returns `true` if the GitHub service is available in this build. |
| `github.permitted() -> boolean` | Returns `true` if `"github"` is declared in the manifest and not refused by the user. |
| `github.listPulls(reqId) -> boolean` | Asks for open PRs in the repository. Dispatches `"pulls"` result. |
| `github.listIssues(reqId) -> boolean` | Asks for open issues in the repository. Dispatches `"issues"` result. |
| `github.planMerge(reqId, upto, [method]) -> boolean` | Asks for the merge commands up to PR `#upto` (`method` is `"squash"`, `"merge"`, or `"rebase"`). Dispatches `"plan"` result. |
| `github.parsePulls(payload) -> table` | Parses `"pulls"` payload into `{ repo = "owner/name", pulls = { { number, head, base, draft }, ... } }`. `repo` is `nil` when the payload has no `repo` line. |
| `github.parseIssues(payload) -> table` | Parses `"issues"` payload into `{ repo = "owner/name", issues = { { number, title, author, labels = {...}, url, updatedAt }, ... } }`. Each issue also has `updated_at`, the same value as `updatedAt`; empty label names are left out. |
| `github.parsePlan(payload) -> table` | Parses `"plan"` payload into a 1-indexed array of command strings: `{ "gh pr merge ...", ... }`. Empty lines are left out. |

`listPulls`, `listIssues`, `planMerge` and the three parsers also have snake_case names (`list_pulls`, `parse_issues`, ...). The parsers skip empty lines and lines with too few columns, and a number that doesn't parse is 0; Umka (`github::parsePulls` etc.) and JavaScript (`redactor.github.parsePulls` etc.) call the same parsers.

### Example

```lua
local github = require("redactor.github")
local commands = require("redactor.commands")

local M = {}

function M.checkIssues()
  if not github.permitted() then
    commands.notifyWarning("GitHub", "GitHub access not permitted")
    return
  end
  github.listIssues(1001)
end

function onGithubResult(kind, reqId, payload)
  if kind == "issues" then
    local data = github.parseIssues(payload)
    commands.notifyInfo("GitHub Issues",
      string.format("Repo %s has %d open issues", data.repo, #data.issues))
  elseif kind == "error" or kind == "denied" then
    commands.notifyError("GitHub Error", payload)
  end
end

return M
```

---

## 9. `redactor.workspace` API

Queries the current workspace / project root and open files:

```lua
local workspace = require("redactor.workspace")
```

| Function | Description |
| :--- | :--- |
| `workspace.getRoot() -> string` | The project root directory (`""` if no project folder is opened). |
| `workspace.getActiveFile() -> string` | Absolute path of the currently active file in the editor (`""` if untitled or no editor). |
| `workspace.getOpenFiles() -> table` | 1-indexed list of file paths currently open in editor tabs. |
| `workspace.findFiles(pattern?) -> table` | 1-indexed list of relative paths matching `pattern` (substring match, capped at 500 entries). Pass `""` or omit `pattern` to list all workspace files. Ignored directories (`.git`, `node_modules`, `build`, `target`, `.cache`) are skipped. |

---

## 10. `redactor.window` API

Manages custom status bar items, window dimensions/focus state, and modal action prompts:

```lua
local window = require("redactor.window")
```

| Function | Description |
| :--- | :--- |
| `window.setStatusBarItem(id, text, commandId?) -> boolean` | Registers or updates a status bar item. If `commandId` is provided, clicking the item executes the specified command. |
| `window.setStatusBarButton(id, text, commandId) -> boolean` | Convenience alias for `setStatusBarItem` with a command trigger. |
| `window.getStatusBarItem(id) -> string` | Retrieves the text of the status bar item, or `""` if not found. |
| `window.removeStatusBarItem(id) -> boolean` | Removes the status bar item with the given `id`. Returns `true` if found and removed. |
| `window.getWidth() -> integer` | Returns the width of the active window in pixels (`0` if no active window). |
| `window.getHeight() -> integer` | Returns the height of the active window in pixels (`0` if no active window). |
| `window.isFocused() -> boolean` | Returns `true` if the active window currently has keyboard focus. |
| `window.showActionPrompt(title, message, actions, callback) -> boolean` | Displays a modal action prompt with `title`, `message`, and a row of action buttons (`actions` table). When an action button is clicked, `callback(action, label)` is called and the modal dismisses. |
| `window.showQuickPick(items, [options], callback) -> boolean` | Displays a fuzzy-searchable list picker palette. `items` can be an array of strings or structured tables `{ {id = "...", label = "...", description = "..."} }`. `options` can be a placeholder string or `{ placeholder = "..." }`. When selected, `callback(id, label)` is invoked. When cancelled or dismissed, `callback(nil)` is invoked. |

### Example

```lua
local window = require("redactor.window")
local commands = require("redactor.commands")

-- Add a status bar item
window.setStatusBarItem("sync_status", "⚡ Synced")

-- Add a clickable status bar button
window.setStatusBarButton("build_btn", "🔨 Build", "project.build")

-- Show an action prompt
window.showActionPrompt("Confirm Build", "Run build for active workspace?", {"Build", "Cancel"}, function(action)
  if action == "Build" then
    commands.notifyInfo("Build", "Starting build...")
  end
end)

-- Show a fuzzy quick pick palette
window.showQuickPick({
  { id = "build", label = "Build Project", description = "Compile all targets" },
  { id = "test",  label = "Run Tests",    description = "Execute unit test suite" },
  { id = "clean", label = "Clean",        description = "Remove build artifacts" }
}, "Select task to run...", function(id, label)
  if id then
    commands.notifyInfo("Task", "Running task: " .. label)
  else
    commands.notifyInfo("Task", "Quick pick cancelled")
  end
end)
```

---

## 11. `redactor.diagnostics` API

Publishes or clears linting, compiler, or analyzer diagnostics (errors, warnings, info, hints) for files in the workspace. These appear as squiggly underlines in the editor, gutter icons (`✕`, `⚠`, `ℹ`, `💡`), cursor hover popups, in the status bar diagnostics summary, and in the sidebar Doctor diagnostics view.

```lua
local diagnostics = require("redactor.diagnostics")
-- or: local diagnostics = require("diagnostics")
```

### Severity Constants

```lua
diagnostics.ERROR       = 1  -- or diagnostics.Severity.Error
diagnostics.WARNING     = 2  -- or diagnostics.Severity.Warning
diagnostics.INFORMATION = 3  -- or diagnostics.Severity.Information (also INFO)
diagnostics.HINT        = 4  -- or diagnostics.Severity.Hint
```

Severity fields in diagnostic items accept:
- Integer constants (`1`, `2`, `3`, `4`)
- Case-insensitive string names: `"error"`, `"warning"`, `"info"`, `"information"`, `"hint"`

### Diagnostic Table Format

Each diagnostic item in a table can specify:
- `startLine` (or `start_line`): 0-based start line (default `0`)
- `startCol` (or `start_col`): 0-based start column (default `0`)
- `endLine` (or `end_line`): 0-based end line (defaults to `startLine`)
- `endCol` (or `end_col`): 0-based end column (defaults to `startCol`)
- `message`: error/warning description string
- `severity`: integer or string severity (default `1` / Error)
- `source`: optional analyzer name (e.g. `"eslint"`, `"luacheck"`)
- `code`: optional rule or error code (e.g. `"W211"`, `"E01"`)

### Functions

| Function | Description |
| :--- | :--- |
| `diagnostics.set(file, [collectionId], diags) -> boolean` | Sets diagnostics for `file`. `collectionId` is optional (defaults to `"default"`). If `diags` is empty or omitted, clears that collection. |
| `diagnostics.clear(file, [collectionId]) -> boolean` | Clears diagnostics for `file` under `collectionId` (defaults to `"default"`). |
| `diagnostics.clearAll([collectionId]) -> boolean` | Clears all diagnostics under `collectionId` across all files. Pass `""` or omit `collectionId` to clear all collections. |
| `diagnostics.get(file, [collectionId]) -> table` | Returns an array of diagnostic tables for `file`. If `collectionId` is omitted, returns all diagnostics across all collections. |

### Example

```lua
local diagnostics = require("redactor.diagnostics")
local editor = require("redactor.editor")
local commands = require("redactor.commands")

local M = {}

function M.lint()
  local path = editor.getFilePath()
  if not path or path == "" then return end

  diagnostics.set(path, "my-linter", {
    {
      start_line = 0,
      start_col = 0,
      end_line = 0,
      end_col = 15,
      message = "Unused local variable",
      severity = diagnostics.WARNING,
      source = "my-linter",
      code = "W101"
    }
  })

  commands.notifyInfo("Linter", "Diagnostics published")
end

return M
```

---

## 12. `redactor.storage` API

The persistent storage module allows plugins to store small text files under `<project>/.redactor/plugins/<plugin>/<key>.txt`.
Requires `permissions = ["storage"]` in the manifest. Keys are 1 to 64 letters, digits, `_` or `-`. Values are limited to 1 MB per key.

```lua
local storage = require("redactor.storage") -- or require("storage")
```

### Functions & Synonyms

| Function | Synonyms | Description |
| :--- | :--- | :--- |
| `storage.readText(key, [default])` | `storage.read_text`, `storage.get` | Reads the text content of `<key>.txt`. Returns string, or `default` if provided, or `nil` if absent. |
| `storage.writeText(key, text)` | `storage.write_text`, `storage.set` | Writes `text` to `<key>.txt`. Returns `true` on success, `false` on failure (e.g. absent permission or > 1 MB). |
| `storage.deleteKey(key)` | `storage.delete_key`, `storage.delete`, `storage.remove` | Deletes `<key>.txt`. Returns `true` if deleted or already absent, `false` on failure. |
| `storage.hasKey(key)` | `storage.has_key`, `storage.has` | Returns `true` if `<key>.txt` exists, `false` otherwise. |
| `storage.listKeys()` | `storage.list_keys`, `storage.list` | Returns an array table of all stored key names (sorted). |

### Example

```lua
local storage = require("redactor.storage")
local commands = require("redactor.commands")

local M = {}

function M.saveState()
  local last_query = "Redactor IDE"
  if storage.set("last_query", last_query) then
    commands.notifyInfo("Storage", "Saved query: " .. last_query)
  end
end

function M.loadState()
  local query = storage.get("last_query", "default_search")
  commands.notifyInfo("Storage", "Loaded query: " .. query)
  local all_keys = storage.list()
  commands.notifyInfo("Storage", "Stored keys: " .. table.concat(all_keys, ", "))
end

return M
```

---

## 13. `redactor.config` API

The configuration module manages per-workspace settings stored under `<project>/.redactor/plugins/<plugin>/config.toml`.
Does not require special permissions. Manifest declarations in `[[configuration]]` or `[[settings]]` in `plugin.toml` define default values and expected types (`"string"`, `"boolean"`, `"integer"`, `"number"`).

Resolution hierarchy for `get`:
1. Workspace saved configuration (`config.toml`)
2. Manifest default value
3. Fallback parameter passed to `config.get(key, default)`
4. `nil` if neither exists

```lua
local config = require("redactor.config") -- or require("config")
```

### Functions & Synonyms

| Function | Synonyms | Description |
| :--- | :--- | :--- |
| `config.get(key, [default])` | - | Returns typed value (boolean, number, string) or `default` (or `nil` if absent). |
| `config.set(key, value)` | - | Sets `key` to `value` (string, boolean, or number), persists to `config.toml`, and triggers `onConfigChanged`. |
| `config.has(key)` | `config.has_key`, `config.hasKey` | Returns `true` if `key` is defined in persisted config or manifest defaults. |

### `onConfigChanged` Callback

A plugin can define `function onConfigChanged(key, value)` or return `onConfigChanged` in its exports table. It is called whenever any config key changes. Re-entrant calls to `config.set` from within `onConfigChanged` are automatically protected against recursion.

### Example

```lua
local config = require("redactor.config")
local commands = require("redactor.commands")

local M = {}

function onConfigChanged(key, value)
  commands.notifyInfo("Config Changed", string.format("%s = %s", key, tostring(value)))
end

function M.applySettings()
  local tab_size = config.get("editor.tabSize", 4)
  local wrap_lines = config.get("editor.wordWrap", true)
  commands.notifyInfo("Settings", string.format("Tab Size: %d, Wrap: %s", tab_size, tostring(wrap_lines)))

  -- Update a setting
  config.set("editor.tabSize", 2)
end

return M
```

---

## 14. `redactor.tasks` API

The tasks module allows executing external commands and processes asynchronously in the background.
Requires `"tasks"` or `"process"` permission declared in `plugin.toml`. The first time a plugin
starts a task in a session, Redactor asks the user to allow it (plugins that ship with the editor
are not asked); a refusal answers what was waiting with exit code -1.

Processes run in Redactor's asynchronous job pool, preventing any UI blocking. Results are safely
marshaled and returned to the main UI thread via dedicated callbacks or the global `onTaskResult` handler.

```lua
local tasks = require("redactor.tasks") -- or require("tasks")
```

### Functions & Synonyms

| Function | Synonyms | Description |
| :--- | :--- | :--- |
| `tasks.permitted()` | - | Returns `true` if the plugin has `"tasks"` or `"process"` permission granted. |
| `tasks.spawn(command, [args], [cwd])` | - | Spawns a background process. `args` is an array of strings, `cwd` is optional working directory. Returns integer `taskId` (> 0) on success, or `nil` on refusal/failure. |
| `tasks.execute(command, [args], [opts_or_cb], [callback])` | - | Spawns a process with a direct callback: `cb(exitCode, output)`. Options table may specify `{ cwd = "..." }`. Returns `taskId`. |
| `tasks.cancel(taskId)` | - | Terminates a running process task. Returns `true` if the cancellation signal was sent. |
| `tasks.isRunning(taskId)` | `tasks.is_running` | Returns `true` if task `taskId` is currently running. |

### Callbacks

1. **Inline Callback (`tasks.execute`)**:
   Pass a function directly to `tasks.execute(cmd, args, function(exitCode, output) ... end)`.
2. **Global / Exported Callback (`onTaskResult`)**:
   Define `function onTaskResult(taskId, exitCode, output)` globally or return it in the plugin module table. Invoked whenever any spawned task finishes.

### Example

```lua
local tasks = require("redactor.tasks")
local commands = require("redactor.commands")

local M = {}

function M.runLinter()
  if not tasks.permitted() then
    commands.notifyWarning("Tasks", "Process execution not permitted")
    return
  end

  tasks.execute("python3", {"-m", "flake8", "src"}, function(exitCode, output)
    if exitCode == 0 then
      commands.notifyInfo("Linter", "All checks passed!")
    else
      commands.notifyWarning("Linter", string.format("Linter exited (%d):\n%s", exitCode, output))
    end
  end)
end

return M
```

---

### `async` and `process`

`process.exec` runs a command in the background, like `tasks.execute`, and `async.run` lets you write the steps in order instead of nesting callbacks. Both need the `"tasks"` or `"process"` permission for the command to start.

```lua
local async = require("async")
local process = require("process")

async.run(function()
  -- Each await suspends the function until the process finishes.
  local code, output = async.await(process.exec("git", {"status", "--short"}, { cwd = "/path/to/repo" }))
  if code ~= 0 then
    error("git status failed: " .. output)
  end
  local code2 = async.await(process.exec("sh", {"-c", "exit 3"}))
  -- code2 == 3
end)
```

| Function | Description |
| :--- | :--- |
| `async.run(fn, ...)` | Runs `fn` as a coroutine. Returns once `fn` awaits something or finishes. An error in `fn` is reported like any other plugin error. |
| `async.await(op)` | Inside `async.run` only: suspends until `op` completes, then returns its results. Calling it elsewhere is an error. |
| `process.exec(cmd, [args], [opts])` | Returns an operation for `async.await`. It resolves to `exitCode, output`. `opts` may set `cwd` and `timeout_ms`. If the process cannot start (no permission), it resolves to `-1`. |

Results are delivered on the main thread, so the code after an `await` runs the same way as a `tasks.execute` callback.

---

## 15. `redactor.decorations` API

The decorations API allows extensions to contribute visual decorations to editor buffers, including line background highlights, gutter glyphs/icons, end-of-line virtual text, and inline inlay badges.

```lua
local decorations = require("redactor.decorations") -- or require("decorations")
```

### Decoration Types

| Kind String | Kind Numeric | Description |
| :--- | :--- | :--- |
| `"line_background"` | `1` | Highlights the full background of a line. |
| `"gutter_icon"` | `2` | Displays a glyph or short text badge in the line gutter. |
| `"eol_text"` | `3` | Appends virtual text at the end of the line (e.g., git blame, inline linter messages). |
| `"inlay_hint"` | `4` | Displays an inline virtual badge at a specific `(line, column)` position. |

### Color Formats

Colors (`color` and `background`) can be supplied either as integer values (`0xRRGGBB` or `0xAARRGGBB`) or hex strings:
- `"#RGB"` (e.g. `"#f00"` for red)
- `"#RRGGBB"` (e.g. `"#ff8800"`)
- `"#RRGGBBAA"` (e.g. `"#ff880033"` for transparent highlights)
- `"0x..."`

### Functions & Synonyms

| Function | Synonyms | Description |
| :--- | :--- | :--- |
| `decorations.permitted()` | - | Always returns `true`. |
| `decorations.set(filePath, [collectionId], decorationsList)` | `decorations.set_decorations` | Replaces all decorations in `collectionId` (default `"default"`) for `filePath`. `decorationsList` is an array of decoration tables `{ line, column, kind, text, color, background }`. |
| `decorations.clear(filePath, [collectionId])` | `decorations.clear_decorations` | Clears decorations belonging to `collectionId` for `filePath`. If `collectionId` is omitted, clears all collections for that file. |
| `decorations.clearAll([collectionId])` | `decorations.clear_all` | Clears all decorations across all files. If `collectionId` is specified, clears only that collection across all files. |
| `decorations.get(filePath, [collectionId])` | `decorations.get_decorations` | Returns an array of decoration tables for the given file and collection. |
| `decorations.getAll(filePath)` | `decorations.get_all` | Returns an array of all decorations across all collections for `filePath`. |
| `decorations.setLineBackground(filePath, [collectionId], line, color)` | `decorations.set_line_background` | Adds a background color highlight on a line (1-based). |
| `decorations.setGutterIcon(filePath, [collectionId], line, icon, [color])` | `decorations.set_gutter_icon` | Adds a glyph or text in the gutter for `line`. |
| `decorations.setEolText(filePath, [collectionId], line, text, [color])` | `decorations.set_eol_text` | Adds virtual text at the end of `line`. |
| `decorations.setInlayHint(filePath, [collectionId], line, column, text, [color], [bg])` | `decorations.set_inlay_hint` | Adds an inline inlay hint badge at `(line, column)`. |

### Example

```lua
local decorations = require("redactor.decorations")
local M = {}

function M.highlightLine(file, line)
  decorations.setLineBackground(file, "coverage", line, "#28a74533")
  decorations.setGutterIcon(file, "coverage", line, "✓", "#28a745")
  decorations.setEolText(file, "coverage", line, " 100% covered", "#6a737d")
end
function M.clear(file)
  decorations.clear(file, "coverage")
end

return M
```

---

## 16. `redactor.events` API

The `redactor.events` module enables plugins to listen and react to document lifecycle events: opening documents, modifying buffer text, saving files, and changing the active editor.

```lua
local events = require("redactor.events") -- or require("events")
```

### Event Handlers & Registration

Plugins can either register listeners programmatically via `events.onDid*` or define top-level functions in their module.

#### Programmatic Listeners

| Function | Synonyms | Description |
| :--- | :--- | :--- |
| `events.onDidOpen(callback)` | `onDidOpenTextDocument`, `on_did_open`, `on_did_open_text_document` | Registers a callback `function(path)` invoked when a document is opened. |
| `events.onDidChange(callback)` | `onDidChangeTextDocument`, `on_did_change`, `on_did_change_text_document` | Registers a callback `function(path)` invoked when a document is modified. |
| `events.onDidSave(callback)` | `onDidSaveTextDocument`, `on_did_save`, `on_did_save_text_document` | Registers a callback `function(path)` invoked when a document is saved to disk. |
| `events.onDidChangeActiveEditor(callback)` | `onDidChangeActive`, `on_did_change_active_editor`, `on_did_change_active` | Registers a callback `function(path)` invoked when the active editor tab changes. |
| `events.onKey(callback)` | `on_key` | Registers a callback `function(key)` invoked on every key press (not auto-repeat). `key` is lower case with modifiers first, such as `"ctrl+shift+p"` or `"escape"`. Observe-only: the key still reaches the editor and the plugin cannot consume it. Lua only. |
| `events.on_buffer_open(callback)` | `onBufferOpen` | Alias for `onDidOpen`. |
| `events.on_buffer_edit(callback)` | `onBufferEdit` | Alias for `onDidChange`, called when a document is modified. |
| `events.on_buffer_save(callback)` | `onBufferSave` | Alias for `onDidSave`. |

#### Exported Global Functions

Alternatively, declare global or module-level entry functions with any of the standard names:
- `function onDidOpenTextDocument(path)` / `function on_did_open_text_document(path)` / `function onDidOpen(path)`
- `function onDidChangeTextDocument(path)` / `function on_did_change_text_document(path)` / `function onDidChange(path)`
- `function onDidSaveTextDocument(path)` / `function on_did_save_text_document(path)` / `function onDidSave(path)`
- `function onDidChangeActiveEditor(path)` / `function on_did_change_active_editor(path)` / `function onDidChangeActive(path)`

### Query Functions

| Function | Synonyms | Description |
| :--- | :--- | :--- |
| `events.permitted()` | - | Always returns `true`. |
| `events.getLastEvent()` | `events.get_last_event` | Returns a table `{ kind = "did_open", kind_id = 1, path = "..." }` for the last dispatched event, or `nil` if none. |
| `events.getLastPath()` | `events.get_last_path` | Returns the path string of the last dispatched event. |
| `events.getLastKind()` | `events.get_last_kind` | Returns the numeric kind id (1: open, 2: change, 3: save, 4: active) of the last dispatched event. |

### Example

```lua
local events = require("redactor.events")
local commands = require("redactor.commands")

local M = {}

-- Programmatic listener registration
events.onDidSave(function(path)
  commands.notifyInfo("Auto-Check", "Document saved: " .. path)
end)

events.onDidChangeActiveEditor(function(path)
  -- React to active tab changes
end)

return M
```

---

## 17. `redactor.sqlite` API

The `redactor.sqlite` module provides in-process access to SQLite databases (file databases and in-memory `:memory:` databases) with automatic resource tracking. All connections opened by a plugin runner are tracked and cleanly closed when the plugin reloads or terminates.

> [!NOTE]
> Requires the `"sqlite"` or `"database"` permission declared in `plugin.toml` `permissions`.
> Without it, `open` returns `-1` and an error, and every other function fails as for a closed
> handle. A handle works only in the plugin that opened it; another plugin's handle reads as closed.

```lua
local sqlite = require("redactor.sqlite") -- or require("sqlite")
```

### Functions

| Function | Synonyms | Description |
| :--- | :--- | :--- |
| `sqlite.permitted()` | - | Returns `true` if `"sqlite"` or `"database"` permission was granted. |
| `sqlite.open(path)` | - | Opens database at `path` (or `":memory:"`). Returns integer handle > 0 on success, or `-1, error` on failure. |
| `sqlite.close(handle)` | - | Closes the connection handle. Returns `true` on success. |
| `sqlite.isOpen(handle)` | `sqlite.is_open` | Returns `true` if handle refers to an active open connection. |
| `sqlite.lastError(handle)` | `sqlite.last_error` | Returns last SQLite error message, or `""` if none. |
| `sqlite.execute(handle, sql [, params])` | - | Executes DDL or DML statements. Optional `params` array binds parameters (`?`). Returns `{ success = bool, rows_affected = int, last_insert_rowid = int, error = string }`. |
| `sqlite.query(handle, sql [, params])` | - | Executes a query. Returns `{ columns = { "col1", ... }, rows = { { val1, ... }, ... }, error = string }`. |
| `sqlite.queryObjects(handle, sql [, params])` | `sqlite.query_objects` | Executes a query and returns a list of row tables: `{ { col1 = val1, ... }, ... }`. |
| `sqlite.queryJson(handle, sql)` | `sqlite.query_json` | Executes a query and returns a JSON string serialized array of objects (e.g. `'[{"id":1}]'`). |
| `sqlite.tables(handle)` | - | Returns an array of table names: `{ "users", "orders" }`. |
| `sqlite.schema(handle, tableName)` | - | Returns the SQL `CREATE TABLE` DDL statement for the table, or `""` if not found. |
| `sqlite.tableInfo(handle, tableName)` | `sqlite.table_info` | Returns a list of column metadata tables: `{ { name = "id", type = "INTEGER", not_null = true, default_val = "", is_pk = true }, ... }`. |

### Example

```lua
local sqlite = require("redactor.sqlite")
local editor = require("redactor.editor")
local commands = require("redactor.commands")

local M = {}

function M.exploreDb()
  if not sqlite.permitted() then
    commands.notifyError("SQLite", "Permission 'sqlite' required")
    return
  end

  local db, err = sqlite.open(":memory:")
  if db < 0 then
    commands.notifyError("SQLite", "Failed to open in-memory database: " .. err)
    return
  end

  sqlite.execute(db, "CREATE TABLE items (id INTEGER PRIMARY KEY, name TEXT, price REAL);")
  sqlite.execute(db, "INSERT INTO items (name, price) VALUES (?, ?);", {"Widget", 19.99})
  sqlite.execute(db, "INSERT INTO items (name, price) VALUES (?, ?);", {"Gadget", 29.50})

  -- Inspect tables and schema
  local tables = sqlite.tables(db)
  local ddl = sqlite.schema(db, "items")

  -- Query structured objects
  local items = sqlite.queryObjects(db, "SELECT * FROM items ORDER BY price DESC;")
  for _, item in ipairs(items) do
    commands.logMessage("Item", string.format("%s: $%.2f", item.name, item.price))
  end

  -- Export to native table viewer tab
  local res = sqlite.query(db, "SELECT id, name, price FROM items ORDER BY id;")
  local csv = table.concat(res.columns, ",") .. "\n"
  for _, row in ipairs(res.rows) do
    csv = csv .. table.concat(row, ",") .. "\n"
  end
  editor.openTable("Items Table", csv)

  sqlite.close(db)
end

return M
```

---

## 18. Complete Example

```lua
local git = require("redactor.git")
local commands = require("redactor.commands")

local M = {}

function M.checkRepo()
  if not git.permitted() then
    commands.notifyWarning("Git", "Git access not permitted")
    return
  end

  git.getStatus(1001)
end

function onGitResult(kind, reqId, payload)
  if kind == "status" then
    local status = git.parseStatus(payload)
    commands.notifyInfo("Git Status",
      string.format("Branch %s: %d modified files", status.branch, #status.files))
  elseif kind == "error" or kind == "denied" then
    commands.notifyError("Git Error", payload)
  end
end

return M
```


