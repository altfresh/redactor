# Redactor Terminal - Product Requirements Document (PRD)

> Outdated: the current plan, with known bugs and missing features, is
> [terminal-roadmap.md](terminal-roadmap.md).

## 1. Overview

**Product Name:** Redactor Terminal  
**Type:** Embedded terminal emulator for the Redactor text editor  
**Target Users:** Developers who need an integrated terminal within their editor  
**Release Target:** Q4 2025 (IDE Demo Release)

---

## 2. Implemented Features

### 2.1 Core Terminal Functionality
- [x] PTY (Pseudo-Terminal) support via `openpty` on Unix, ConPTY on Windows
- [x] VT100/ANSI escape sequence parsing and rendering
- [x] Configurable terminal command (default: user's shell from $SHELL)
- [x] Terminal resize handling (SIGWINCH equivalent via PTY resize)
- [x] Cursor positioning and display control
- [x] Basic text rendering with colors

### 2.2 Input Handling
- [x] Standard key input (letters, numbers, symbols)
- [x] Extended key support:
  - Arrow keys (Up/Down/Left/Right)
  - Function keys (F1-F12)
  - Home/End, PageUp/PageDown
  - Insert/Delete
- [x] Modifier key combinations:
  - Ctrl+Letter (a-z, 0-9)
  - Ctrl+Arrow keys
  - Alt+key sequences (Escape prefix)
  - Shift+Tab
- [x] Bracketed paste mode support (`\x1b[?2004h`)
- [x] Mouse tracking via ANSI escape sequences (CSI ?1002/1003 h)

### 2.3 Mouse Support
- [x] Mouse click events sent to terminal applications
- [x] Mouse wheel scrolling support
- [x] Scrollback navigation via mouse wheel

### 2.4 Scrollback Buffer
- [x] Scrollback buffer storage (10,000 lines default)
- [x] Shift+PageUp/PageDown to navigate scrollback
- [x] Mouse wheel scrolling through history
- [x] Press Escape or Q to return to current view
- [x] Live reloading of terminal when config changes

### 2.5 Selection
- [x] Visual selection with mouse drag (when mouse tracking enabled)
- [x] Shift+Click to extend selection

### 2.6 Configuration
- [x] Configurable terminal command via `redactor.toml`
- [x] Terminal colorscheme customization in config
- [x] Live config reloading on file save

---

## 3. Features Not Yet Implemented (Pre-Release)

### 3.1 High Priority
| Feature | Description | Files to Modify |
|---------|-------------|-----------------|
| **Copy to Clipboard** | Copy selected text to system clipboard | `TerminalUI.cpp` |
| **Middle-click Paste** | Paste from clipboard on middle mouse click | `TerminalUI.cpp` |
| **Selection Rendering** | Visual highlight of selected text in terminal | `TerminalUI.cpp`, `VtWindow.cpp` |
| **Terminal Tab/Splits** | Multiple terminal instances | `TerminalUI.hpp/cpp`, `Redactor.cpp` |
| **Process Termination** | Proper cleanup when terminal process exits | `Teletype.cpp` |
| **Terminal Window Title** | Update title bar with terminal window title | `VtWindow.cpp`, `TerminalUI.cpp` |

### 3.2 Medium Priority
| Feature | Description |
|---------|-------------|
| **Terminal Search** | Search in terminal output (Ctrl+Shift+F) |
| **Clickable URLs** | Detect and make URLs clickable |
| **Async I/O** | Non-blocking terminal reads for better performance |
| **Configurable Scrollback** | Allow setting scrollback size in config |

### 3.3 Lower Priority
| Feature | Description |
|---------|-------------|
| **Ligature Support** | Programming font ligatures |
| **Multiple Shells** | Dropdown to choose shell (bash/zsh/fish) |
| **Terminal Profiles** | Named configurations for different terminals |
| **Scrollback Search** | Search within scrollback history |

---

## 4. Technical Debt & Known Issues

### 4.1 Bugs to Fix
- [ ] Terminal may not properly handle all edge cases for cursor positioning
- [ ] Some escape sequences may not be fully implemented
- [ ] Process cleanup may leak resources on termination

### 4.2 Improvements Needed
- [ ] Optimize rendering (only redraw changed cells)
- [ ] Add proper error handling for PTY failures
- [ ] Improve memory usage for scrollback buffer

---

## 5. Configuration Reference

```toml
# redactor.toml

# Terminal command (optional)
# terminal_cmd = ["powershell"]  # Windows example

# Terminal colors
terminal.background = "#222222"
terminal.default    = "#CCCCCC"
terminal.black      = "#000000"
terminal.red        = "#EE3333"
terminal.green      = "#33EE33"
terminal.yellow     = "#EEEE33"
terminal.blue       = "#3333EE"
terminal.cyan       = "#33EEEE"
terminal.magenta    = "#EEEE33"
terminal.white      = "#EEEEEE"

# Light colors
terminal.light_black      = "#777777"
terminal.light_red        = "#FF7777"
terminal.light_green      = "#77FF77"
terminal.light_yellow     = "#FFFF77"
terminal.light_blue       = "#7777FF"
terminal.light_cyan       = "#77FFFF"
terminal.light_magenta    = "#FFFF77"
terminal.light_white      = "#FFFFFF"
```

---

## 6. Keyboard Shortcuts Reference

| Shortcut | Action |
|----------|--------|
| Arrow Keys | Move cursor |
| Ctrl+Arrow | Move by word |
| Ctrl+C/V/X/A | Copy/Paste/Cut/Select All (when no selection) |
| Shift+PageUp/Down | Navigate scrollback |
| Mouse Wheel | Scroll through scrollback |
| Escape/Q | Exit scrollback view |
| F1-F12 | Function keys |
| Home/End | Line start/end |
| PageUp/PageDown | Page navigation |

---

## 7. Success Criteria for Release

- [ ] Terminal launches and runs shell without crashes
- [ ] Basic commands (ls, cat, grep) work correctly
- [ ] Colors render properly
- [ ] Mouse input works in applications that support it
- [ ] Scrollback navigation works
- [ ] Live config reload works
- [ ] Multiple terminals can be opened
- [ ] Copy to clipboard works
- [ ] No memory leaks during extended use

---

## 8. Files Modified

| File | Changes |
|------|---------|
| `src/Terminal/TerminalUI.cpp` | Extended key maps, mouse handling, scroll support |
| `src/Terminal/TerminalUI.hpp` | Added Reload() method |
| `src/Terminal/VtWindow.cpp` | Mouse tracking, scrollback buffer, selection support |
| `src/Terminal/VtWindow.hpp` | Added scrollback, selection fields |
| `src/Terminal/Teletype.hpp` | Fixed move constructor for Teletype |
| `src/Basics/FS.cpp` | Added Now() and ModificationTime() |
| `src/Basics/FS.hpp` | Added FS::Now() and FS::ModificationTime() declarations |
| `src/Redactor/Redactor.cpp` | Live config reload integration |
| `src/Redactor/Redactor.hpp` | Added config_mtime field |
