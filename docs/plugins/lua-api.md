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
permissions = ["git"]   # required for redactor.git

[[commands]]
id = "mylua.run"
title = "My Lua: Run"
category = "My Lua"
shortcut = "Ctrl+Shift+L"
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
- `require("redactor.ui")` (or `require("ui")`)
- `require("redactor.git")` (or `require("git")`)

---

## 3. `redactor.git` API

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

Convenience parsers are provided to transform raw tab-delimited Git payloads into Lua tables:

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

- `git.parseBranches(payload: string) -> table`
  Returns:
  ```lua
  {
    current = "main",
    branches = { "main", "dev" }
  }
  ```

- `git.parseCommits(payload: string) -> table`
  Returns array of commit records:
  ```lua
  {
    { hash = "...", shortHash = "...", author = "...", date = "...", summary = "..." },
    ...
  }
  ```

- `git.parseStashes(payload: string) -> table`
  Returns array of stash records:
  ```lua
  {
    { index = "stash@{0}", date = "...", message = "..." },
    ...
  }
  ```

---

## 4. Complete Example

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
