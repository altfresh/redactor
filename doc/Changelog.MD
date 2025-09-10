# Changelog

## [0.12.0]
- Fix line highlight going out of bounds
- Scroll to the cursor when performing certain actions (arrow keys, selecting, etc)

## [0.11.0]
- Text undo
- Line swapping
- Bugfixes

## [0.10.0]
- More VT escape sequences
- Fixed a bug with closing all files
- Fixed a buggy Ctrl+X behavior
- Fixed dragging on tab bar hover
- Added work in progress context menus
- Added work in progress Ctrl+P like in vscode

## [0.9.0]
- Added shortcut list
- Clicking on a tab automatically focuses the editor

## [0.8.0]
- Saving empty files
- Basic selection
- Cursor dragging
- Improve statusbar
- Allow selection out of bounds
- Improve paragraph selection
- Remove redundant autocomplete sidebar
- Add tabs
- Fix cancelling saving empty files
- Bug fixes

## [0.7.0]
- Sidebar scrolling
- Create new empty file
- Bug fixes
- Fix document detection
- Show an error if opening a binary file
- Diff viewer

## [0.6.0]

### Added
- Config for editor backgrounds
- Config for tree-sitter scope colors
- LSP autocomplete popup
- Proper highlighting for markdown

### Improvements
- Overhaul and unclutter the UI

### Fixes
- Fix process termination on windows terminal
- Fix macOS build (@Matoo125)
- Fixed crashes
- Fix text view scrolling below/above text.
- LSP was slowing down the program, now less so due to completion debounce.

### Internal
- Scoping for

## [0.5.0]

### Added

- A config file (redactor.toml)
  * Terminal: Custom command
  * Terminal: Custom colorscheme
  * UI: Custom fonts
  * UI: Custom UI

### Improvements

- LSP: Optimize JSON generation
- LSP: Improve path handling (especially on Windows)
- File tree: Fix Linux compilation error and use std::filesystem for better cross platform support

### Fixes

- Fix various crashes
- LSP: Fix invalid cursor positions causing errors
- LSP: Fix bug with LSP server crashing
- Terminal: Fix hangup when using ZSH

### Internal

- Removed the `Str` type in favor of `std::string_view`

## [0.4.0]

### Added

- Terminal for Windows using ConPTY
- WIP VT sequence parser

### Internal

- Switched to C++20 standard officially.

## [0.3.0]

### Added

- Editor: simple table view
- LSP: Added support for vtsls
- LSP: Added support for completions

### Fixes

- Fixed rendering bug where it wouldn't properly invalidate out of bounds objects.
- Fixed messy layout in file title bar.

### Improvements

- LSP: Failsafes for errors
- LSP: Improved JSON serialization/deserialization.

## [0.2.0]

### Added
- LSP: Added support for `textDocument` lifecycle events:
  - `didOpen`
  - `didChange`
  - `didClose`
- LSP: Added support for `textDocument/publishDiagnostics` notification.
- The doctor (+) button now shows clangd diagnostics for the current file.
- LSP: Refactored JSON RPC away from LSP handling

### Fixes
- Fixed crashes in MsgQue.

## [0.1.0]

### Internal

- LSP: Tracking message responses in JSON RPC.
- LSP: Parsing JSON RPC responses.
- LSP: Types for initial message types (initialize/didOpen/didChange/didClose/complete)
- Changed about 30% of the code to follow the style guide.
- Added Changelog.MD
- Added [Contributing.MD](./Contributing.MD)
