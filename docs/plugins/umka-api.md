# Redactor IDE: Umka Plugin API Reference

Redactor embeds a real **Umka** (https://github.com/vtereshkov/umka-lang)
compiler and VM for authoring plugins and custom commands. A plugin's
`.um` script is compiled and run by the actual Umka interpreter — full
language support (variables, control flow, functions, structs, etc.), not
a restricted subset.

Each plugin script runs **sandboxed**: it cannot touch the real
filesystem, start processes, use the network or load native libraries. The
only way a script can affect Redactor or the outside world is through the
host functions documented below. The one that reaches outside the editor,
`github.um` (section 5), is narrow (it can only read the project's pull
requests through `gh`, with commands the host builds) and needs a permission
declared in the manifest and the user's consent.

---

## 1. Plugin Directory Structure

Plugins are loaded automatically from the `extensions/` directory of
Redactor's resource root, as `extensions/<plugin-name>/`. The resource
root is the process's working directory when that holds `assets/icons2.png`
(running from the source tree or an unpacked release), otherwise the
directory of the executable, or the one above it (`Paths::Resource`, see
`src/Basics/Paths.cpp`). It is *not* the project folder you opened, and
there's no separate per-user plugin directory (e.g. under `~/.config/`):
every plugin lives in that one `extensions/` folder.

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
permissions = []   # optional; e.g. ["git", "github", "storage", "tasks", "sqlite", "files"]
enabled = true     # optional; true by default, set false to deactivate by default

[[commands]]
id = "myplugin.sayHello"
title = "My Plugin: Say Hello"
category = "My Plugin"
shortcut = "Ctrl+Shift+U"
entry = "sayHello"

[[configuration]]
name = "editor.tabSize"
title = "Tab Size"
type = "integer"      # "string", "boolean", "integer", "number"
default = "4"
description = "Number of spaces per indentation level"
```

`permissions` lists what the plugin asks to be allowed beyond editing
text. `"git"` enables `git.um` (section 5b), `"github"` enables `github.um`
(section 5), `"storage"` enables `storage.um` (section 5c), `"tasks"` (or `"process"`)
enables `tasks.um` (section 5h), `"sqlite"` (or `"database"`) enables `sqlite.um`
(section 5k), and `"files"` enables `workspace::readText`, `installCourse` and `openFolder` (section 5e); without them
those modules' functions refuse. A manifest alone never grants Git or GitHub access:
the user is also asked the first time the plugin uses them in a session.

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
fn openDiff*(title: str, patch: str)
fn openTable*(title: str, csv: str): bool
fn getFilePath*(): str
fn getLanguage*(): str
fn isDirty*(): bool
fn save*(): bool
fn setCursor*(line: int, col: int): bool
fn setSelection*(fromLine: int, fromCol: int, toLine: int, toCol: int): bool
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
| `editor::openDiff(title, patch)` | Shows the unified diff `patch` in the built-in diff viewer, in a tab named `title` (opening the same title again updates that tab). Text that isn't a parseable diff is shown line by line. |
| `editor::openTable(title, csv)` | Shows tabular data from a CSV string in an interactive `TableView` tab named `title` (reopening with the same title updates that tab). Returns `true` on success. |
| `editor::getFilePath()` | File path of the active buffer (`""` if untitled or no active editor). |
| `editor::getLanguage()` | Language identifier of the active buffer (e.g. `"cpp"`, `"python"`, `"umka"`, or `""`). |
| `editor::isDirty()` | Whether the buffer has unsaved changes. |
| `editor::save()` | Saves the active buffer to disk (`true` on success). |
| `editor::setCursor(line, col)` | Sets the primary cursor position to `(line, col)` and clears selection. |
| `editor::setSelection(fromLine, fromCol, toLine, toCol)` | Sets the selection anchor to `(fromLine, fromCol)` and cursor to `(toLine, toCol)`. |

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
fn getInputText*(id: str): str
fn setInputText*(id: str, value: str): bool
fn newGap*(width: real, height: real): int
fn newSpacer*(): int
fn newRow*(): int
fn newColumn*(): int
fn newModal*(id: str): int
fn addChild*(parent: int, child: int)
fn showModal*(modal: int, onResult: str): bool
fn closeModal*()
fn getZoom*(target: str): real
fn setZoom*(target: str, factor: real): bool
fn zoomIn*(target: str): bool
fn zoomOut*(target: str): bool
fn zoomReset*(target: str): bool
```

| Function | Description |
| :--- | :--- |
| `ui::newText(content)` | A static text label. |
| `ui::newButton(id, label)` | A clickable button. |
| `ui::newTextInput(id, placeholder, value)` | An interactive single-line text input with cursor, selection, and keyboard support. |
| `ui::getInputText(id)` | Reads the current text content of a text input by its `id` in the active modal or sidebar panel. |
| `ui::setInputText(id, value)` | Sets the text content and cursor of a text input by its `id`. |
| `ui::newGap(width, height)` | Fixed pixel spacing. |
| `ui::newSpacer()` | Elastic space that pushes siblings apart. |
| `ui::newRow()` / `ui::newColumn()` | A container laying its children out horizontally/vertically. |
| `ui::newModal(id)` | A styled container meant to be the top-level widget passed to `showModal`. |
| `ui::addChild(parent, child)` | Appends `child` to `parent`'s children. No-op if either handle is invalid or `parent` isn't a container. |
| `ui::showModal(modal, onResult)` | Displays `modal` over the window that ran this command. Returns `false` (no-op) if there's no window context (e.g. run outside a real editor window, as in a test). |
| `ui::closeModal()` | Dismisses whichever plugin modal is currently open, if any. |
| `ui::getZoom(target)` | Reads the current zoom factor for a UI target (`"filetree"`, `"terminal"`, `"editor"`, `"sidebar"`, `"global"`). Returns 1.0 if unsupported or no window. |
| `ui::setZoom(target, factor)` | Sets the zoom factor for `target` (clamped between 0.25 and 4.0). Returns `true` on success. |
| `ui::zoomIn(target)` | Increments zoom factor for `target` by 0.1. |
| `ui::zoomOut(target)` | Decrements zoom factor for `target` by 0.1. |
| `ui::zoomReset(target)` | Resets zoom factor for `target` to default 1.0. |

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
  calling `showModal` again from `onResult`. The user's input text can be
  read inside `onResult` using `ui::getInputText(id)`.
- Dialogs auto-size to their content; there's no way to set an explicit
  width/height.

---

## 5. Host API: `github.um`

Reads the open GitHub pull requests of the project's repository, or asks
for the commands that would merge a stack. The host runs the `gh` command
line tool on a worker thread with arguments it builds itself: a script
names no program, argument or path, and **nothing here merges anything**
(merging is the user's, from the Pull Requests sidebar).

```umka
import "github.um"

fn available*(): bool                                    // this build can use GitHub at all
fn permitted*(): bool                                    // declared in the manifest, and not refused
fn listPulls*(reqId: int): bool                          // ask for the open PRs
fn planMerge*(reqId: int, upto: int, method: str): bool  // ask for the merge commands up to PR #upto
fn listIssues*(reqId: int): bool                          // ask for the open issues (read-only)
```

The two requests return at once (`false` when the plugin didn't declare
`permissions = ["github"]`); the answer is a call to **one fixed function
the plugin must export**, on the main thread, never from inside the call
that asked:

```umka
fn onGithubResult*(kind: str, reqId: int, payload: str) { ... }
```

| `kind`     | `payload` |
|------------|-----------|
| `"pulls"`  | `repo owner/name`, then one line per PR: `number<TAB>head branch<TAB>base branch<TAB>draft (true/false)` — the paste format of `extensions/pr-stack` |
| `"issues"` | `repo owner/name`, then one line per open issue: `number<TAB>title<TAB>author login<TAB>labels (comma-joined)<TAB>url<TAB>last updated (Unix seconds, UTC; 0 when GitHub's date is unreadable)`. Tabs and newlines in a title become spaces; a comma in a label becomes `;`. At most 200 issues. Read-only: nothing is written to GitHub |
| `"plan"`   | the `gh` commands that would merge the stack from its bottom PR up to `upto`, one per line (a `{uuid}` in a polling command is the id GitHub returns for that merge) |
| `"error"`  | what went wrong: `gh` missing or not logged in, a PR that isn't in a linear stack, a conflict... |
| `"denied"` | the user refused |

`method` is `squash`, `merge` or `rebase`; empty uses `pr.merge_method`
from the config.

**Consent.** The first time a plugin that declared the permission calls
`listPulls` or `planMerge` in a session, Redactor asks the user. Until they
answer, nothing runs; a "no" is remembered until Redactor is closed (v1:
nothing is saved to disk) and every later request is answered `"denied"`.
A request outstanding when the plugin is hot-reloaded is dropped, since
the new script didn't ask for it, and so is one whose plugin is gone.

The `req_id` is yours: use it to match answers to requests.

**Parsers.** Three functions read a payload into typed values, so a plugin
doesn't split the lines itself. They need no permission (they only read the
text you pass), skip empty lines and lines with too few columns, and give 0 for
a number that doesn't parse. They are the same parsers as Lua's
`github.parsePulls` etc.

```umka
type Pull* = struct {
  number: int
  head: str
  base: str
  draft: bool
}
type Pulls* = struct {
  hasRepo: bool      // the payload had a "repo" line
  repo: str          // owner/name
  pulls: []Pull
}
type Issue* = struct {
  number: int
  title: str
  author: str
  labels: []str      // empty names left out
  url: str
  updatedAt: int     // Unix seconds, UTC
}
type Issues* = struct {
  hasRepo: bool
  repo: str
  issues: []Issue
}

fn parsePulls*(payload: str): Pulls     // a "pulls" payload
fn parseIssues*(payload: str): Issues   // an "issues" payload
fn parsePlan*(payload: str): []str      // a "plan" payload: one command per element, empty lines left out
```

```umka
fn onGithubResult*(kind: str, reqId: int, payload: str) {
  if kind == "pulls" {
    for _, pr in github::parsePulls(payload).pulls {
      printf("#%d %s -> %s\n", pr.number, pr.head, pr.base)
    }
  }
}
```

---

## 5b. Host API: `git.um`

For inspecting and controlling the project's Git repository. Runs all operations
on background worker threads without blocking the editor UI. Needs
`permissions = ["git"]` in the manifest and the user's consent.

```umka
import "git.um"

fn available*(): bool
fn permitted*(): bool

// Status and query operations
fn getStatus*(reqId: int): bool
fn getBranches*(reqId: int): bool
fn getCommits*(reqId: int, maxCount: int, ref: str): bool
fn getStashes*(reqId: int): bool
fn getDiff*(reqId: int, path: str, staged: bool): bool

// Staging and commit operations
fn stageFile*(reqId: int, path: str): bool
fn unstageFile*(reqId: int, path: str): bool
fn stageAll*(reqId: int): bool
fn discardFile*(reqId: int, path: str): bool   // throws the file's changes away; path must be inside the repo
fn showCommit*(reqId: int, hash: str): bool    // answered as "diff"
fn getFileHistory*(reqId: int, path: str, maxCount: int): bool // commits that touched a repo-relative file, newest first; answered as "file_history"
fn showCommitFile*(reqId: int, hash: str, path: str): bool     // one file's diff in one commit; answered as "diff"
fn openFile*(path: str): bool                  // opens a repo-relative file in the editor now (no answer); false if refused
fn openConflict*(path: str): bool              // like openFile, and jumps to the file's first change or conflict; false if refused
fn activeFile*(): str                          // repo-relative path of the active editor's file ("" if none); cheap, safe to call while rendering
fn commit*(reqId: int, message: str): bool

// Branch and stash operations
fn switchBranch*(reqId: int, branch: str): bool
fn createBranch*(reqId: int, branch: str): bool
fn stash*(reqId: int, message: str): bool
fn stashPop*(reqId: int, stashRef: str): bool
fn stashDrop*(reqId: int, stashRef: str): bool

// Sync and remote operations
fn fetch*(reqId: int, remote: str): bool
fn pull*(reqId: int, remote: str, branch: str): bool
fn push*(reqId: int, remote: str, branch: str, setUpstream: bool): bool
```

The requests return immediately (`false` if the plugin didn't declare
`permissions = ["git"]`); results are delivered asynchronously via
**one fixed function the plugin must export**, on the main thread:

```umka
fn onGitResult*(kind: str, reqId: int, payload: str) { ... }
```

Optionally it exports `fn onGitChanged*() { ... }` (no arguments). Redactor calls it
on the main thread when the window's git state changes: the branch, ahead/behind,
or the set of changed files. It is only called for a plugin the user allowed Git,
and only when the plugin exports it.

| `kind`            | `payload` |
|-------------------|-----------|
| `"status"`        | Line 1: `branch<TAB>current_branch<TAB>ahead<TAB>behind<TAB>upstream_branch`. Subsequent lines: `file<TAB>is_staged (0 or 1)<TAB>state<TAB>path` (state: `unmodified`, `modified`, `staged`, `untracked`, `deleted`, `renamed`, `conflicted`, `ignored`) |
| `"branches"`      | Line 1: `current<TAB>current_branch`. Subsequent lines: `branch<TAB>name` |
| `"commits"`       | One line per commit: `hash<TAB>short_hash<TAB>author<TAB>date<TAB>summary` |
| `"file_history"`  | Same lines as `"commits"`, for one file (answer to `getFileHistory`) |
| `"stashes"`       | One line per stash: `stash@{index}<TAB>date<TAB>message` |
| `"diff"`          | Raw unified diff text (also the answer to `showCommit`) |
| `"discard"`       | `"ok"` on success |
| `"stage"`         | `"ok"` on success |
| `"unstage"`       | `"ok"` on success |
| `"stage_all"`     | `"ok"` on success |
| `"commit"`        | `"ok"` on success |
| `"switch_branch"` | `"ok"` on success |
| `"create_branch"` | `"ok"` on success |
| `"stash"`         | Git message or `"ok"` on success |
| `"stash_pop"`     | Git message or `"ok"` on success |
| `"stash_drop"`    | Git message or `"ok"` on success |
| `"fetch"`         | Git message or `"ok"` on success |
| `"pull"`          | Git message or `"ok"` on success |
| `"push"`          | Git message or `"ok"` on success |
| `"error"`         | What went wrong (e.g. `"Not a git repository"`, `"No folder is open"` in a window without a folder (git then isn't run), conflict, execution failure) |
| `"denied"`        | The user refused Git access |

**Parsers.** Four functions read a payload into typed values. They need no
permission, skip empty lines and lines with too few columns, and give 0 for a
number that doesn't parse. They are the same parsers as Lua's `git.parseStatus`
etc.

```umka
type StatusFile* = struct {
  staged: bool
  state: str         // "modified", "untracked", ... as in the table above
  path: str
}
type Status* = struct {
  hasBranch: bool    // the payload had a "branch" line; the next four come from it
  branch: str
  ahead: int
  behind: int
  upstream: str
  files: []StatusFile
}
type Branches* = struct {
  hasCurrent: bool   // the payload had a "current" line
  current: str
  branches: []str
}
type Commit* = struct {
  hash: str
  shortHash: str
  author: str
  date: str
  summary: str
}
type Stash* = struct {
  index: str         // "stash@{0}"
  date: str
  message: str
}

fn parseStatus*(payload: str): Status
fn parseBranches*(payload: str): Branches
fn parseCommits*(payload: str): []Commit   // also reads a "file_history" payload
fn parseStashes*(payload: str): []Stash
```

```umka
fn onGitResult*(kind: str, reqId: int, payload: str) {
  if kind == "status" {
    s := git::parseStatus(payload)
    printf("%s: %d changed, %d ahead\n", s.branch, len(s.files), s.ahead)
  }
}
```

**Consent.** The Source Control extension that ships with Redactor is trusted and
never asked. For any other plugin, the first time it calls any `git.um` function in
a session, Redactor asks the user with an interactive dialog. If approved, requests execute;
if refused, `"denied"` is returned for current and future requests until Redactor is restarted.

---

## 5c. Host API: `storage.um`

A plugin's own small text files, kept in the project:
`<project>/.redactor/plugins/<plugin>/<key>.txt`. Needs `permissions = ["storage"]`
in the manifest. There's no consent prompt: the files stay in the folder the user
has open, and the plugin can't name a path.

```umka
import "storage.um"

fn readText*(key: str): str              // "" if the file doesn't exist
fn writeText*(key: str, text: str): bool // false if refused or too big (1 MB)
fn deleteKey*(key: str): bool            // true if removed or already absent; false on error
fn listKeys*(): []str                    // sorted array of all stored keys
fn hasKey*(key: str): bool               // true if key exists
fn get*(key: str, defaultVal: str): str  // defaultVal if the key does not exist
fn set*(key: str, val: str): bool        // synonym for writeText
fn remove*(key: str): bool               // synonym for deleteKey
```

| Function | Description |
| :--- | :--- |
| `storage::readText(key)` | Reads the text content of `<key>.txt`. Returns `""` if absent or not permitted. |
| `storage::writeText(key, text)` | Writes `text` to `<key>.txt`. Returns `false` if refused or size exceeds 1 MB. |
| `storage::deleteKey(key)` | Deletes `<key>.txt`. Returns `true` if deleted or already absent; `false` on failure. |
| `storage::listKeys()` | Returns a sorted `[]str` of all valid stored keys for this plugin. |
| `storage::hasKey(key)` | Returns `true` if `<key>.txt` exists. |
| `storage::get(key, defaultVal)` | Reads `<key>.txt`, or returns `defaultVal` if the file doesn't exist. |
| `storage::set(key, val)` | Synonym for `writeText(key, val)`. |
| `storage::remove(key)` | Synonym for `deleteKey(key)`. |

Keys are 1 to 64 letters, digits, `_` or `-`; any other key is refused. A plugin
can only reach its own folder. Values are capped at 1 MB per key.

---

## 5d. Host API: `config.um`

Scoped plugin configuration persisted per-workspace in `<workspace>/.redactor/plugins/<plugin>/config.toml`.
Does not require special permissions. Values declared in `[[configuration]]` or `[[settings]]` in `plugin.toml` provide defaults and type hints.

Resolution order for `get`:
1. Workspace saved configuration (`config.toml`)
2. Manifest default value
3. Fallback argument passed to `get` / `getBool`
4. Empty string `""` or `false`

```umka
import "config.um"

fn get*(key: str, defaultVal: str): str     // Reads config string
fn set*(key: str, value: str): bool         // Writes config string and persists to config.toml
fn has*(key: str): bool                     // Returns true if key exists in config or manifest
fn getBool*(key: str, defaultVal: bool): bool // Reads config as boolean
fn setBool*(key: str, value: bool): bool    // Writes "true" or "false"

// Optional exported callback invoked when any config key changes:
fn onConfigChanged*(key: str, value: str)
```

| Function | Description |
| :--- | :--- |
| `config::get(key, defaultVal)` | Returns the string value for `key`, falling back to manifest default or `defaultVal`. |
| `config::set(key, value)` | Sets `key` to `value`, writes to `<workspace>/.redactor/plugins/<plugin>/config.toml`, and fires `onConfigChanged`. |
| `config::has(key)` | Returns `true` if `key` is present in persisted config or manifest defaults. |
| `config::getBool(key, defaultVal)` | Convenience helper returning boolean value (`true`/`false`). |
| `config::setBool(key, value)` | Convenience helper writing boolean value. |

### `onConfigChanged` Callback

If the plugin exports `fn onConfigChanged*(key: str, value: str)`, it is automatically invoked whenever a configuration setting is updated (either by `config::set` or UI interaction). Re-entrant calls inside `onConfigChanged` are safely guarded to prevent recursion loops.

---

## 5e. Sidebar panels (`[[panels]]`)

A panel is a view in the sidebar's activity bar, with a button of its own. Declare
one in the manifest:

```toml
[[panels]]
id = "board"
title = "Kanban"
render = "renderBoard"
icon = "kanban"   # optional
```

`icon` picks the activity bar button's icon from the editor's built-in set; without it the panel gets the generic `panel` icon. Names: `outline`, `debugger`, `agent`, `pull_request`, `roadmap`, `panel`, `kanban`, `issues`, `preview`, `lessons`, `git`, `sqlite`, `search`, `file_tree`, `term`, `extensions`, `home`, `settings`.

The `render` function runs each time the panel comes on screen, after each click on
it, and after any plugin command runs. Only the panel on screen is rendered. It builds a widget tree with `ui.um` and
hands the root to `panel.um`:

```umka
import (
  "panel.um"
  "ui.um"
)

fn renderBoard*(panel: str) {
  root := ui::newColumn()
  ui::addChild(root, ui::newText("Hello"))
  ui::addChild(root, ui::newButton("hi", "Say hi"))
  panel::setRoot(root)   // false if there's no root or no panel being rendered
}

fn onPanelEvent*(panel: str, id: str) {
  // a button with id "hi" was clicked
}
```

- Buttons and text inputs are interactive. Read what was typed with
  `ui::getInputText(id)` (and set it with `ui::setInputText(id, value)`); pressing
  Enter in an input calls `onPanelEvent(panel, "submit:" + id)`, so it can't be
  mistaken for a button with the same id.
- Clicks run after the frame, not inside the drawing code, so `onPanelEvent` can
  change the view safely.
- A panel that never calls `setRoot` shows nothing.

---

## 5e. Host API: `workspace.um`

Queries the current project root and open files:

```umka
import "workspace.um"

fn getRoot*(): str
fn getActiveFile*(): str
fn getOpenFiles*(): []str
fn findFiles*(pattern: str): []str
fn readText*(path: str): str
fn installCourse*(name: str): str
fn openFolder*(path: str): bool
```

| Function | Description |
| :--- | :--- |
| `workspace::getRoot()` | The project root directory (`""` if no project folder is opened). |
| `workspace::getActiveFile()` | Absolute path of the currently active file in the editor (`""` if untitled or no editor). |
| `workspace::getOpenFiles()` | Dynamic array of file paths currently open in editor tabs. |
| `workspace::findFiles(pattern)` | Dynamic array of relative paths matching `pattern` (substring match, capped at 500 entries). Pass `""` to list all workspace files. Ignored directories (`.git`, `node_modules`, `build`, `target`, `.cache`) are skipped. |
| `workspace::readText(path)` | The text of a file in the project folder, for a plugin with `permissions = ["files"]`. `path` is relative to the project root. `""` if there is no such file, if it is over 4 MB, if the plugin lacks the permission, or if `path` would leave the folder (an absolute path, a `..`, or a symbolic link out). Read-only. |
| `workspace::installCourse(name)` | For a plugin with `permissions = ["files"]`: copies the course `name` that comes with the editor (its `courses/<name>` folder) to `~/redactor-courses/<name>` and returns that path, or `""` if there is no such course or it can't be copied. A course already there is left exactly as it is, so what the learner did survives. `name` is letters, digits, `_` and `-` only. |
| `workspace::openFolder(path)` | For a plugin with `"files"`: opens the folder as the window's project, as Open Folder does (and the sidebar shows its files). `false` if `path` isn't an existing folder. |

---

## 5f. Host API: `window.um`

Registers custom status bar items, inspects window dimensions and focus state, and presents action prompts:

```umka
import "window.um"

type QuickPickItem* = struct {
  id: str
  label: str
  description: str
}

fn setStatusBarItem*(id: str, text: str): bool
fn setStatusBarButton*(id: str, text: str, commandId: str): bool
fn getStatusBarItem*(id: str): str
fn removeStatusBarItem*(id: str): bool
fn getWidth*(): int
fn getHeight*(): int
fn isFocused*(): bool
fn showActionPrompt*(title: str, message: str, actions: []str, onResult: str): bool
fn showQuickPick*(items: []str, placeholder: str, onResult: str): bool
fn showQuickPickItems*(items: []QuickPickItem, placeholder: str, onResult: str): bool
```

| Function | Description |
| :--- | :--- |
| `window::setStatusBarItem(id, text)` | Registers or updates a text status bar item. |
| `window::setStatusBarButton(id, text, commandId)` | Registers or updates a clickable status bar item that executes `commandId` when clicked. |
| `window::getStatusBarItem(id)` | Retrieves the current text of status bar item `id`, or `""` if not found. |
| `window::removeStatusBarItem(id)` | Removes the status bar item `id`. Returns `true` if found and removed. |
| `window::getWidth()` | Returns the active window width in pixels (`0` if no active window). |
| `window::getHeight()` | Returns the active window height in pixels (`0` if no active window). |
| `window::isFocused()` | Returns `true` if the active window currently has keyboard focus. |
| `window::showActionPrompt(title, message, actions, onResult)` | Displays a modal dialog with `title`, `message`, and action buttons. Clicking an action button dismisses the modal and invokes the plugin's exported `fn onResult*(action: str, label: str)` with the selected button's name. |
| `window::showQuickPick(items, placeholder, onResult)` | Displays a fuzzy-searchable list picker dialog for simple strings. When chosen, invokes exported `fn onResult*(item: str)` (or `(id: str, label: str)`). |
| `window::showQuickPickItems(items, placeholder, onResult)` | Displays a fuzzy-searchable list picker dialog for structured `QuickPickItem`s. When chosen, invokes exported `fn onResult*(id: str, label: str)`. |

### Example

```umka
import (
  "commands.um"
  "window.um"
)

fn onPromptResult*(action: str, label: str) {
  if action == "Proceed" {
    commands::notifyInfo("Action", "User chose Proceed")
  }
}

fn onTaskPicked*(id: str, label: str) {
  commands::notifyInfo("Task Selected", "Running: " + label)
}

fn showPrompt*() {
  window::setStatusBarItem("plugin_status", "Active")
  window::setStatusBarButton("plugin_btn", "Run", "myplugin.run")

  actions := [2]str{"Proceed", "Cancel"}
  window::showActionPrompt("Confirm", "Do you want to proceed?", actions, "onPromptResult")

  items := [2]window::QuickPickItem{
    window::QuickPickItem{id: "build", label: "Build Project", description: "Compile targets"},
    window::QuickPickItem{id: "test",  label: "Run Tests",    description: "Run unit tests"}
  }
  window::showQuickPickItems(items, "Select task...", "onTaskPicked")
}
```

---

## 5g. Host API: `diagnostics.um`

Publishes or clears linting, compiler, or analyzer diagnostics (errors, warnings, info, hints) for files in the workspace. These appear as squiggly underlines in the editor, gutter icons (`✕`, `⚠`, `ℹ`, `💡`), cursor hover popups, in the status bar diagnostics summary, and in the sidebar Doctor diagnostics view.

Diagnostics are organized by target file and `collectionId` (e.g. `"my-linter"`, `"typecheck"`), allowing multiple independent plugins and LSP servers to report diagnostics without overwriting each other.

```umka
import "diagnostics.um"

type DiagnosticSeverity* = enum {
  Error = 1,
  Warning = 2,
  Information = 3,
  Hint = 4
}

type Diagnostic* = struct {
  startLine: int
  startCol: int
  endLine: int
  endCol: int
  message: str
  severity: int     // DiagnosticSeverity: 1=Error, 2=Warning, 3=Info, 4=Hint
  source: str       // Optional source name, e.g. "eslint", "ruff"
  code: str         // Optional rule/error code, e.g. "E501"
}

fn set*(file: str, collectionId: str, diags: []Diagnostic): bool
fn clear*(file: str, collectionId: str): bool
fn clearAll*(collectionId: str): bool
fn get*(file: str, collectionId: str): []Diagnostic
fn getAll*(file: str): []Diagnostic
```

| Function | Description |
| :--- | :--- |
| `diagnostics::set(file, collectionId, diags)` | Sets the list of diagnostics for `file` under `collectionId`. Replaces any existing diagnostics for that collection on the file. If `diags` is empty, clears that collection. |
| `diagnostics::clear(file, collectionId)` | Removes all diagnostics for `file` under `collectionId`. |
| `diagnostics::clearAll(collectionId)` | Clears all diagnostics published under `collectionId` across all files. |
| `diagnostics::get(file, collectionId)` | Retrieves the current list of diagnostics for `file` under `collectionId`. |
| `diagnostics::getAll(file)` | Retrieves all diagnostics for `file` across all active collections. |

### Example

```umka
import (
  "commands.um"
  "diagnostics.um"
  "editor.um"
)

fn lintCurrentFile*() {
  path := editor::getFilePath()
  if len(path) == 0 {
    return
  }

  diags := make([]diagnostics::Diagnostic, 1)
  diags[0] = diagnostics::Diagnostic{
    startLine: 0,
    startCol: 0,
    endLine: 0,
    endCol: 10,
    message: "Naming convention violated",
    severity: int(diagnostics::DiagnosticSeverity.Warning),
    source: "style-checker",
    code: "W001"
  }

  diagnostics::set(path, "style-checker", diags)
  commands::notifyInfo("Linter", "Published 1 diagnostic")
}
```

---

## 5h. Host API: `tasks.um`

Spawns external processes and background tasks asynchronously off the main thread.
Requires `"tasks"` or `"process"` permission declared in `plugin.toml`.

Processes run in Redactor's asynchronous job pool, safely avoiding UI freezes. When
the command terminates, the output and exit code are delivered to the main thread via
the exported callback `fn onTaskResult*(taskId: int, exitCode: int, output: str)`.

```umka
import "tasks.um"

fn permitted*(): bool
fn spawn*(command: str, args: []str, cwd: str): int
fn spawnWithInput*(command: str, args: []str, cwd: str, input: str, timeoutMs: int): int
fn cancel*(taskId: int): bool
fn isRunning*(taskId: int): bool

// Callback invoked when a spawned background task completes:
fn onTaskResult*(taskId: int, exitCode: int, output: str)
```

| Function | Description |
| :--- | :--- |
| `tasks::permitted()` | Returns `true` if the plugin has `"tasks"` or `"process"` permission granted. |
| `tasks::spawn(command, args, cwd)` | Spawns `command` with arguments `args` in directory `cwd` (pass `""` for workspace root). Returns a unique `taskId` (> 0), or `0` on refusal or error. |
| `tasks::spawnWithInput(command, args, cwd, input, timeoutMs)` | Like `spawn`, and the program reads `input` on its standard input (otherwise its stdin is empty). Any size: it is handed over in a private temporary file, removed when the task ends. The program is stopped after `timeoutMs` milliseconds (`0`: the default 30 s; at most 10 minutes), and `onTaskResult` then gets exit code `-1`. |
| `tasks::cancel(taskId)` | Terminates a running process task. Returns `true` if the signal was sent. |
| `tasks::isRunning(taskId)` | Returns `true` if the task is currently active/running. |

**Running Umka programs.** The command `"@umka"` is the Umka interpreter that
ships with Redactor (the `umka` program next to the editor), so a plugin can run an
Umka program, with input, on a machine that has nothing else installed:

```umka
args := [1]str{"exercises/07_factorial.um"}
taskId := tasks::spawnWithInput("@umka", args, "", "5\n", 5000)   // output arrives in onTaskResult
```

If the editor has no bundled `umka`, `"@umka"` is the `umka` found on the `PATH`.

### Example

```umka
import (
  "commands.um"
  "tasks.um"
)

fn runBuild*() {
  if !tasks::permitted() {
    commands::notifyWarning("Tasks", "Process execution not permitted")
    return
  }

  args := [1]str{"--version"}
  taskId := tasks::spawn("git", args, "")
  if taskId > 0 {
    commands::notifyInfo("Tasks", sprintf("Spawned task #%d", taskId))
  }
}

fn onTaskResult*(taskId: int, exitCode: int, output: str) {
  commands::notifyInfo("Task Finished",
    sprintf("Task #%d exited with code %d:\n%s", taskId, exitCode, output))
}
```

---

## 5i. Host API: `decorations.um`

Provides custom visual decorations on buffers: line background highlights/tints, gutter icons/glyphs,
end-of-line virtual text annotations, and inline inlay badges.

Decorations are organized by target file and `collectionId` (e.g. `"coverage"`, `"blame"`, `"linter"`),
allowing independent plugins to manage visual annotations without conflicts.

```umka
import "decorations.um"

type DecorationKind* = enum {
  LineBackground = 1,
  GutterIcon = 2,
  EolText = 3,
  InlayHint = 4
}

type Decoration* = struct {
  line: int
  column: int
  kind: int
  text: str
  color: uint32      // 0xRRGGBBAA hex
  background: uint32 // 0xRRGGBBAA hex
}

fn permitted*(): bool
fn set*(filePath: str, collectionId: str, decs: []Decoration): bool
fn clear*(filePath: str, collectionId: str): bool
fn clearAll*(): bool
fn get*(filePath: str, collectionId: str): []Decoration
fn getAll*(filePath: str): []Decoration
fn setLineBackground*(filePath: str, collectionId: str, line: int, color: uint32): bool
fn setGutterIcon*(filePath: str, collectionId: str, line: int, icon: str, color: uint32): bool
fn setEolText*(filePath: str, collectionId: str, line: int, text: str, color: uint32): bool
fn setInlayHint*(filePath: str, collectionId: str, line: int, column: int, text: str, color: uint32, background: uint32): bool
```

| Function | Description |
| :--- | :--- |
| `decorations::permitted()` | Always returns `true`. |
| `decorations::set(file, col, decs)` | Replaces decorations for `file` under `col` with `decs`. Pass empty array to clear. |
| `decorations::clear(file, col)` | Clears decorations for `file` in collection `col` (or all collections if `col` is `""`). |
| `decorations::clearAll()` | Clears all decorations across all files and collections. |
| `decorations::get(file, col)` | Returns decorations for `file` under `col`. |
| `decorations::getAll(file)` | Returns all decorations for `file` across all collections. |
| `decorations::setLineBackground(file, col, line, color)` | Convenience helper to tint line background. |
| `decorations::setGutterIcon(file, col, line, icon, color)` | Convenience helper to display a glyph in the gutter. |
| `decorations::setEolText(file, col, line, text, color)` | Convenience helper to display virtual text at line end. |
| `decorations::setInlayHint(file, col, line, col, text, color, bg)` | Convenience helper to display an inline inlay badge. |

### Example

```umka
import (
  "commands.um"
  "decorations.um"
)

fn annotate*() {
  decorations::setLineBackground("src/main.um", "coverage", 0, 0x28A7452AU)
  decorations::setGutterIcon("src/main.um", "coverage", 0, "✓", 0x28A745FFU)
  decorations::setEolText("src/main.um", "blame", 0, " Matej • 2 days ago", 0x888888AAU)
  decorations::setInlayHint("src/main.um", "types", 0, 5, ": void", 0xAAAAAAFFU, 0x33333388U)
  commands::notifyInfo("Decorations", "Applied decorations")
}
```

---

## 5j. Host API: `events.um`

The `events.um` module and document lifecycle dispatch hooks allow plugins to react to editor events such as opening documents, editing buffer contents, saving files, and switching between active editor tabs.

### Event Handlers

Plugins can export any of the following top-level functions in their `main.um`:

- `fn onDidOpenTextDocument*(path: str)` (or `fn onDidOpen*(path: str)`)
  Called immediately when a text document is opened in an editor tab.
- `fn onDidChangeTextDocument*(path: str)` (or `fn onDidChange*(path: str)`)
  Called whenever a document's content is modified in the buffer.
- `fn onDidSaveTextDocument*(path: str)` (or `fn onDidSave*(path: str)`)
  Called after a document has been successfully saved to disk.
- `fn onDidChangeActiveEditor*(path: str)` (or `fn onDidChangeActive*(path: str)`)
  Called when the active/focused editor tab changes to a different file.

> [!NOTE]
> Event handlers are guarded against recursive re-entrancy. Modifying buffer contents inside `onDidChangeTextDocument` will not trigger a nested change event dispatch.

### Types

```umka
type DocumentEventKind* = enum {
  DidOpen = 1;
  DidChange = 2;
  DidSave = 3;
  DidChangeActive = 4;
}

type DocumentEvent* = struct {
  kind: int
  path: str
}
```

### Functions

- `fn permitted*(): bool`
  Returns `true` if event inspection is permitted (no special manifest permission required).
- `fn getLastPath*(): str`
  Returns the file path associated with the most recent document event.
- `fn getLastKind*(): int`
  Returns the numeric kind id of the most recent document event (1 to 4).
- `fn getLastEvent*(): DocumentEvent`
  Returns a `DocumentEvent` struct containing `kind` and `path` of the last document event.

### Example

```umka
import (
  "events.um"
  "commands.um"
)

fn onDidSaveTextDocument*(path: str) {
  commands::notifyInfo("Auto-Linter", "Saved file: " + path)
}

fn onDidChangeActiveEditor*(path: str) {
  // Update plugin status or state for the new active document
}
```

---

## 5k. Host API: `sqlite.um`

The `sqlite.um` module gives plugins fast, in-process access to SQLite databases (both file-based databases and in-memory `:memory:` databases) with automatic resource tracking. All database connections opened by a plugin are tracked and cleanly finalized upon plugin reload or teardown.

> [!NOTE]
> Requires the `"sqlite"` or `"database"` permission declared in `plugin.toml` `permissions`.
> Without it, `open` returns `-1` and every other function fails as for a closed handle. A handle
> works only in the plugin that opened it; another plugin's handle reads as closed.

### Types

```umka
type ExecResult* = struct {
  success: bool
  rowsAffected: int
  lastInsertRowId: int
  error: str
}
```

### Functions

```umka
import "sqlite.um"

fn permitted*(): bool
fn open*(path: str): int
fn close*(handle: int): bool
fn isOpen*(handle: int): bool
fn lastError*(handle: int): str
fn execute*(handle: int, sql: str): ExecResult
fn queryJson*(handle: int, sql: str): str
fn getTables*(handle: int): []str
fn getTableSchema*(handle: int, table: str): str
```

| Function | Description |
| :--- | :--- |
| `sqlite::permitted()` | Returns `true` if the plugin was granted `"sqlite"` or `"database"` permission. |
| `sqlite::open(path)` | Opens a database at `path` (or `":memory:"`). Returns a positive integer handle on success, or `-1` on failure. |
| `sqlite::close(handle)` | Closes an open database handle. Returns `true` on success. |
| `sqlite::isOpen(handle)` | Checks whether `handle` refers to an active, open connection. |
| `sqlite::lastError(handle)` | Returns the most recent SQLite error message for this connection, or `""` if none. |
| `sqlite::execute(handle, sql)` | Executes DDL or DML statements (e.g. `CREATE TABLE`, `INSERT`, `UPDATE`, `DELETE`). Returns an `ExecResult` struct containing `success`, `rowsAffected`, `lastInsertRowId`, and `error`. |
| `sqlite::queryJson(handle, sql)` | Runs a `SELECT` query and serializes the result set as a JSON array of objects (e.g. `[{"id":1,"name":"Alice"}]`). Returns `"[]"` on error. |
| `sqlite::getTables(handle)` | Returns a dynamic array of table names in the database. |
| `sqlite::getTableSchema(handle, table)` | Returns the SQL `CREATE TABLE` DDL definition for the specified table name, or `""` if not found. |

### Example

```umka
import (
  "sqlite.um"
  "commands.um"
  "editor.um"
)

fn queryUsers*() {
  if !sqlite::permitted() {
    commands::notifyError("SQLite", "Permission 'sqlite' required")
    return
  }

  h := sqlite::open(":memory:")
  if h < 0 {
    commands::notifyError("SQLite", "Failed to open in-memory DB")
    return
  }

  sqlite::execute(h, "CREATE TABLE users (id INTEGER PRIMARY KEY, name TEXT, email TEXT);")
  sqlite::execute(h, "INSERT INTO users (name, email) VALUES ('Alice', 'alice@example.com'), ('Bob', 'bob@example.com');")

  json := sqlite::queryJson(h, "SELECT id, name, email FROM users ORDER BY id;")
  commands::notifyInfo("Users Query", json)

  // Display tabular results directly in Redactor's native table viewer
  csv := "id,name,email\n1,Alice,alice@example.com\n2,Bob,bob@example.com\n"
  editor::openTable("Users View", csv)

  sqlite::close(h)
}
```

---

## 5l. Host API: `json.um`

Reads values out of a JSON text by path. No permission is needed, and nothing is kept
between calls: each call parses `text` again, so read what you need once into your own
variables.

```umka
import "json.um"

fn isValid*(text: str): bool
fn has*(text: str, path: str): bool
fn getStr*(text: str, path: str): str
fn getInt*(text: str, path: str, fallback: int): int
fn getReal*(text: str, path: str, fallback: real): real
fn getBool*(text: str, path: str, fallback: bool): bool
fn getLen*(text: str, path: str): int
```

A path names a place in the text: `""` is the whole text, `name` a member of an object,
`[2]` an element of an array, and they chain: `items[0].tags[1]`. A key is whatever
stands between the dots and brackets, so a key that itself contains `.` or `[` can't be
reached.

| Function | Description |
| :--- | :--- |
| `json::isValid(text)` | Whether `text` is exactly one JSON value. |
| `json::has(text, path)` | Whether there is a value at `path`. |
| `json::getStr(text, path)` | A string as it is, a number or `true`/`false` as text; `""` for anything else, a container, or nothing at `path`. |
| `json::getInt` / `getReal` / `getBool` | The number or boolean at `path`, or `fallback` if there is none of that kind. |
| `json::getLen(text, path)` | How many elements an array has, or members an object has; `-1` for any other value or nothing at `path`. |

```umka
manifest := readManifest()
for i := 0; i < json::getLen(manifest, ""); i++ {
  name := json::getStr(manifest, sprintf("[%d].name", i))
}
```

---

## 5m. Host API: `regex.um`

Tests a regular expression against a text. No permission is needed. The pattern is
JavaScript's (what the editor's find bar uses with its `.*` option): `\d`, `\s`, groups,
lookbehind, `^` and `$` at each line's edge; `.` does not cross a line break.

```umka
import "regex.um"

fn test*(pattern: str, text: str, ignoreCase: bool): bool
fn isValid*(pattern: str): bool
```

| Function | Description |
| :--- | :--- |
| `regex::test(pattern, text, ignoreCase)` | Whether the pattern matches at least one character of `text`. A pattern that doesn't compile, or that takes more than half a second, matches nothing. |
| `regex::isValid(pattern)` | Whether the pattern compiles. |

---

## 6. Complete Example: Word Count Plugin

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

## 7. Reloading Changes

Redactor polls loaded plugins' `.um` files roughly once a second
(`ExtHost::PollForChanges()`, called from `SDL_AppIterate`) and
recompiles and rebinds a plugin's commands when its file's mtime changes
— no restart needed. If the edited script fails to compile, the reload
is skipped and the previously working version keeps running; check the
Doctor log panel for the compile error.

---

## 8. Not Yet Implemented

The following are **not available yet** — do not build a plugin that
depends on them:

- **Moving the cursor / changing the selection.** `editor.um` can read
  and edit text (section 3), but nothing sets the cursor position or
  selection.
- **Multi-step dialogs without a round-trip, and sized/styled dialogs.** See
  the limitations listed under `ui.um` (section 4).

- **Merging from a plugin.** `github.um` reads and plans; only the
  Pull Requests sidebar merges, after its own confirmation.
- **Remembering a GitHub consent across sessions.**

This document will be updated as they land.
