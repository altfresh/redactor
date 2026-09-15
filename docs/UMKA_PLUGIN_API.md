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

---

## 2. Host API: `commands.um`

The only host module currently available to plugin scripts is
`commands.um`, for logging and simple user-facing notifications:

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

## 3. Complete Example: Hello World Plugin

`extensions/hello-world/plugin.toml`:

```toml
[plugin]
name = "hello-world"
version = "1.0.0"
description = "Minimal working example"
author = "Community"
main = "main.um"

[[commands]]
id = "helloWorld.sayHello"
title = "Hello World: Say Hello"
category = "Hello World"
entry = "sayHello"
```

`extensions/hello-world/main.um`:

```umka
import "commands.um"

fn shout(s: str): str {
  return s + "!!!"
}

fn sayHello*() {
  commands::logMessage(shout("hello from a real Umka plugin"))
  commands::notifyInfo("Hello World", "Command ran successfully")
}
```

---

## 4. Reloading Changes

Redactor polls loaded plugins' `.um` files roughly once a second
(`ExtHost::PollForChanges()`, called from `SDL_AppIterate`) and
recompiles and rebinds a plugin's commands when its file's mtime changes
— no restart needed. If the edited script fails to compile, the reload
is skipped and the previously working version keeps running; check the
Doctor log panel for the compile error.

---

## 5. Not Yet Implemented

The following are **not available yet** — do not build a plugin that
depends on them:

- **`editor` module** (reading/writing the open buffer, cursor,
  selection). No plugin API currently has access to the active editor at
  all.
- **`ui` module / declarative dialogs** (`ui.Row`, `ui.Modal`,
  `ui.Button`, etc.). There is no Umka-facing widget API.

Both are planned; this document will be updated as they land.
