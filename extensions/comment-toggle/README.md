# Comment Toggle

Comments out the line the cursor is on with `// `, or uncomments it if it already starts with `//`.

## Usage

| Command | Shortcut |
|---|---|
| Comment Toggle: Toggle Line Comment | Ctrl+/ |

You can also run it from the command palette (Ctrl+Shift+P).

- The comment goes after the line's indentation, so `    return x;` becomes `    // return x;`.
- Uncommenting removes `// `, or a bare `//`.
- Each toggle is one undo step.

## Limitations

- Only the cursor's line is toggled, even with a selection spanning several lines.
- Always uses `//`, whatever the file's language (no `#` for Python or shell, no `<!-- -->` for HTML).

## How it works

It's an [Umka](https://github.com/vtereshkov/umka-lang) plugin (`main.um`). It reads the line with `editor::getLine()` and rewrites it with `editor::remove()` and `editor::insertText()`. Use it as a starting point for your own plugin. The full host API is in `docs/UMKA_PLUGIN_API.md`.
