# Redactor IDE: Umka Plugin & Declarative UI API Reference

Redactor provides an embedded **Umka** runtime for authoring type-safe, lightweight, and hot-reloadable plugins, custom commands, and interactive UI extensions.

---

## 📁 1. Plugin Directory Structure

Plugins are loaded automatically from:
- **Global**: `~/.config/redactor/plugins/<plugin-name>/`
- **Workspace**: `<workspace-root>/extensions/<plugin-name>/`

### Minimal Plugin Layout:
```text
my-awesome-plugin/
├── plugin.toml         # Plugin manifest and command declarations
└── main.umka           # Main script entry point
```

### Manifest Schema (`plugin.toml`):
```toml
[plugin]
name = "my-awesome-plugin"
version = "1.0.0"
description = "Adds custom code actions and interactive dialogs"
author = "Community"
main = "main.umka"

[[commands]]
id = "myplugin.openDialog"
title = "My Plugin: Open Interactive Dialog"
category = "My Plugin"
shortcut = "Ctrl+Shift+U"
entry = "open_dialog"

[[commands]]
id = "myplugin.sortLines"
title = "My Plugin: Sort Selected Lines"
category = "My Plugin"
shortcut = "Alt+S"
entry = "sort_selection"
```

---

## 🎨 2. Declarative UI Module (`import "ui"`)

The `ui` module provides type-safe constructors for building immediate-mode layouts without writing low-level drawing code.

### 2.1 Container Widgets

#### `ui.Row(children: []ui.Widget, opts: ui.Style = {}): ui.Widget`
Arranges child widgets horizontally from left to right.
```umka
ui.Row({
    padding_x: 8,
    padding_y: 4,
    align_y: ui.AlignCenter,
    background: 0x1f2335FF,
    children: [
        ui.Icon("sparkle", 0x7aa2f7FF, 16),
        ui.Gap(8, 0),
        ui.Text("AI Code Assistant", 0xc0caf5FF)
    ]
})
```

#### `ui.Column(children: []ui.Widget, opts: ui.Style = {}): ui.Widget`
Arranges child widgets vertically from top to bottom.

#### `ui.Modal(id: str, children: []ui.Widget, opts: ui.Style = {}): ui.Widget`
Creates a floating centered modal dialog card with shadow elevation.

---

### 2.2 Interactive & Leaf Widgets

| Function | Description | Example |
| :--- | :--- | :--- |
| `ui.Button(id, label, on_click, opts)` | Clickable button with hover states | `ui.Button("btn_run", "Run", fn(id: str, val: str) { ... })` |
| `ui.Text(content, color, font)` | Static formatted text label | `ui.Text("Status: OK", 0x73dacaFF, "font.ui")` |
| `ui.TextInput(id, placeholder, value, on_change)` | Text input field with placeholder | `ui.TextInput("query", "Search symbol...", "", on_search)` |
| `ui.Icon(name, color, size)` | Vector icon from Redactor icon pack | `ui.Icon("activity_git", 0x7aa2f7FF, 18)` |
| `ui.Gap(width, height)` | Fixed pixel spacing spacer | `ui.Gap(0, 16)` (Vertical gap of 16px) |
| `ui.Spacer(flex = 1.0)` | Elastic spring taking remaining space | `ui.Spacer(1.0)` (Pushes following elements to the right) |

---

### 2.3 Style Properties (`ui.Style`)

```umka
type Style = struct {
    width:            ui.Dimension      // ui.Auto(), ui.Px(100), ui.Percent(1.0)
    height:           ui.Dimension      // ui.Auto(), ui.Px(32),  ui.Percent(1.0)
    padding_x:        real32            // Horizontal padding in pixels
    padding_y:        real32            // Vertical padding in pixels
    align_x:          real32            // Alignment: 0.0 (Left), 0.5 (Center), 1.0 (Right)
    align_y:          real32            // Alignment: 0.0 (Top),  0.5 (Center), 1.0 (Bottom)
    background:       uint32            // RGBA hex color (e.g. 0x24283bFF)
    border:           uint32            // RGBA hex color (e.g. 0x7aa2f7FF)
    text_color:       uint32            // Text color (default: 0xFFFFFFFF)
    font:             str               // "font.ui" or "font.code"
    font_size:        real32            // Font size in points
}
```

---

## 💻 3. Editor API Module (`import "editor"`)

The `editor` module allows plugins to inspect and manipulate text buffers, selections, and cursors.

```umka
// Read & Write
fn get_text(): str
fn get_line(line_index: int): str
fn insert(line: int, col: int, text: str)
fn remove(from_line: int, from_col: int, to_line: int, to_col: int)

// Cursors & Selections
type Position = struct { line: int, col: int }
type Selection = struct { start: Position, end: Position }

fn get_cursor(): Position
fn set_cursor(pos: Position)
fn get_selection(): Selection
fn has_selection(): bool

// Diffs & Formatting
fn apply_diff(diff_text: str)
fn format_document()
```

---

## ⚡ 4. Command & Notification Module (`import "commands"`)

```umka
// Dynamic Command Registration
fn register(id: str, title: str, category: str, shortcut: str, callback: fn())
fn execute(id: str): bool

// UI Notifications
fn notify_info(title: str, message: str)
fn notify_warning(title: str, message: str)
fn notify_error(title: str, message: str)
```

---

## 🚀 5. Complete Example: Interactive Line Sorter Plugin

`extensions/line-sorter/main.umka`:
```umka
import (
    "ui"
    "editor"
    "commands"
)

// Command entry point declared in plugin.toml
fn sort_selection() {
    if !editor.has_selection() {
        commands.notify_warning("Line Sorter", "Please select lines to sort.")
        return
    }

    sel := editor.get_selection()
    lines := editor.get_text_range(sel.start, sel.end)
    
    // Sort lines alphabetically
    sorted := sort_string_lines(lines)
    
    // Replace selected range
    editor.remove(sel.start.line, sel.start.col, sel.end.line, sel.end.col)
    editor.insert(sel.start.line, sel.start.col, sorted)
    
    commands.notify_info("Line Sorter", "Lines sorted successfully!")
}

// Interactive Dialog Example
fn open_sort_dialog(): ui.Widget {
    return ui.Modal("sort_dialog", {
        width: ui.Px(400),
        background: 0x24283bFF,
        border: 0x7aa2f7FF,
        children: [
            ui.Row({
                padding_x: 12, padding_y: 8,
                children: [
                    ui.Icon("sparkle", 0x7aa2f7FF, 16),
                    ui.Gap(8, 0),
                    ui.Text("Sort Options", 0xc0caf5FF)
                ]
            }),
            ui.Gap(0, 12),
            ui.Row({
                padding_x: 12,
                children: [
                    ui.Button("btn_asc", "A -> Z (Ascending)", fn(id: str, val: str) {
                        sort_selection_asc()
                    }),
                    ui.Gap(8, 0),
                    ui.Button("btn_desc", "Z -> A (Descending)", fn(id: str, val: str) {
                        sort_selection_desc()
                    })
                ]
            })
        ]
    })
}
```

---

## 🔄 6. Hot-Reloading Workflow

During plugin development:
1. Edit your `.umka` script in Redactor.
2. Save the file (<kbd>Ctrl+S</kbd>).
3. Redactor automatically reloads and re-binds your plugin within **5 milliseconds** without restarting the editor or losing open tabs.
