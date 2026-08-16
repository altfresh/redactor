# Redactor -- Features & Release Readiness

> **Version**: Pre-release (latest: v0.12.0)
> **Last updated**: March 2026
> **Target**: IDE Demo Release (originally Q4 2025)

---

## Table of Contents

1. [Project Overview](#1-project-overview)
2. [Implemented Features](#2-implemented-features)
3. [Partial / Work-in-Progress Features](#3-partial--work-in-progress-features)
4. [Requirements Before Release](#4-requirements-before-release)
5. [Uncertainties & Open Questions](#5-uncertainties--open-questions)
6. [Technical Debt](#6-technical-debt)

---

## 1. Project Overview

Redactor is a cross-platform text editor written in C++20 using SDL3. It targets
macOS, Linux, Windows, and WebAssembly (Emscripten). The project uses a custom
immediate-mode UI framework, Tree-sitter for syntax highlighting, a built-in LSP
client, and an integrated terminal emulator.

**Tech stack**: C++20, CMake 3.29+, SDL3/SDL3_ttf/SDL3_image, Tree-sitter,
wasm3, cJSON, toml-c, xdiff.

**Codebase size**: ~121 source files, ~10,500 lines of C++ in `src/`.

---

## 2. Implemented Features

### 2.1 Core Text Editing

| Feature | Status | Key files |
|---------|--------|-----------|
| Line-based text buffer (insert, remove, cursor nav) | Complete | `src/TextEngine/Buffer.cpp` |
| Full UTF-8 support | Complete | `src/Basics/Utf8.hpp` |
| Text selection (shift+arrow, mouse drag) | Complete | `src/TextEngine/Editor.cpp` |
| Clipboard copy/cut/paste (SDL3 clipboard) | Complete | `src/TextEngine/Editor.cpp` |
| Word/paragraph navigation (Ctrl+Arrow, Ctrl+Up/Down) | Complete | `src/TextEngine/Editor.cpp` |
| Line move up/down (Alt+Up/Down) | Complete | `src/TextEngine/Editor.cpp` |
| Undo (Ctrl+Z) with batch grouping | Complete | `src/TextEngine/TxtActionLog.cpp` |
| Tab handling (auto-detects spaces vs tabs) | Complete | `src/TextEngine/Editor.cpp` |
| Binary file detection and rejection | Complete | `src/TextEngine/DocDetect.cpp` |
| Document type detection (line endings, indent style) | Complete | `src/TextEngine/DocDetect.cpp` |
| Line ending normalization on read/write | Complete | `src/TextEngine/DocDetect.cpp` |

### 2.2 File Management

| Feature | Status | Key files |
|---------|--------|-----------|
| Multi-tab editor | Complete | `src/Redactor/TabView.cpp` |
| Open file dialog (Ctrl+O, multi-select) | Complete | `src/Redactor/Redactor.cpp` |
| New empty file (Ctrl+N) | Complete | `src/Redactor/Redactor.cpp` |
| Save / Save As (Ctrl+S) | Complete | `src/Redactor/EditorController.cpp` |
| Close tab with dirty-check popup (Ctrl+W) | Complete | `src/Redactor/Redactor.cpp` |
| Duplicate file detection (focus existing tab) | Complete | `src/Redactor/Redactor.cpp` |
| CLI argument for opening file or directory | Complete | `src/Boot/Boot_Redactor.cpp` |

### 2.3 File Tree / Sidebar

| Feature | Status | Key files |
|---------|--------|-----------|
| Recursive directory indexing | Complete | `src/Redactor/FileTree.cpp` |
| Expand/collapse tree nodes | Complete | `src/Redactor/FileTree.cpp` |
| Click-to-open files from tree | Complete | `src/Redactor/FileTree.cpp` |
| Four sidebar views (File Tree, Doctor, Extensions, Shortcuts) | Complete | `src/Redactor/Redactor.cpp` |
| Scrollable sidebar with clip overflow | Complete | `src/Redactor/Redactor.cpp` |
| Open folder dialog when no project loaded | Complete | `src/Redactor/Redactor.cpp` |

### 2.4 Text Rendering & Layout

| Feature | Status | Key files |
|---------|--------|-----------|
| Line number gutter | Complete | `src/TextEngine/TextEngine.cpp` |
| Current-line highlighting | Complete | `src/TextEngine/TextEngine.cpp` |
| Selection highlighting (single/multi-line) | Complete | `src/TextEngine/TextEngine.cpp` |
| Smooth scroll animation | Complete | `src/TextEngine/TextEngine.cpp` |
| Cursor-follows-viewport | Complete | `src/TextEngine/TextEngine.cpp` |
| Diff-line styling (green/red/blue backgrounds) | Complete | `src/TextEngine/TextEngine.cpp` |

### 2.5 Diff Viewer

| Feature | Status | Key files |
|---------|--------|-----------|
| Unified diff parsing | Complete | `src/TextEngine/Diff.cpp` |
| Color-coded diff rendering (added/removed/context) | Complete | `src/TextEngine/DiffVis.cpp` |
| Read-only mode for diff files | Complete | `src/TextEngine/Editor.cpp` |
| Error reporting with line/column context | Complete | `src/TextEngine/Diff.cpp` |

### 2.6 CSV Table View

| Feature | Status | Key files |
|---------|--------|-----------|
| CSV parsing into grid | Complete | `src/TextEngine/TableView.cpp` |
| Auto-sizing columns | Complete | `src/TextEngine/TableView.cpp` |
| Drag-to-pan navigation | Complete | `src/TextEngine/TableView.cpp` |
| Toggle between text and table view | Complete | `src/TextEngine/TableView.cpp` |

### 2.7 Configuration System

| Feature | Status | Key files |
|---------|--------|-----------|
| TOML-based config (`redactor.toml`) | Complete | `src/Redactor/Config.cpp` |
| UI scale, custom fonts | Complete | `src/Redactor/Config.cpp` |
| Terminal command & colorscheme (16 ANSI colors) | Complete | `src/Redactor/Config.cpp` |
| Editor colorscheme (syntax scopes, cursor, gutter, background) | Complete | `src/Redactor/Config.cpp` |
| Debug log context filtering | Complete | `src/Redactor/Config.cpp` |
| Validation with error reporting | Complete | `src/Redactor/Config.cpp` |
| Live config reload on save | Complete | `src/Redactor/Redactor.cpp` |

### 2.8 UI System & Window Management

| Feature | Status | Key files |
|---------|--------|-----------|
| Custom immediate-mode UI framework | Complete | `src/UI/Builder.cpp`, `src/UI/Layout.cpp` |
| Borderless window with custom titlebar | Complete | `src/Redactor/Redactor.cpp` |
| Hit-test window dragging and edge resize | Complete | `src/Redactor/Redactor.cpp` |
| Minimize/maximize/restore/close buttons | Complete | `src/Redactor/Redactor.cpp` |
| UI zoom (Ctrl+= / Ctrl+-) | Complete | `src/Redactor/Redactor.cpp` |
| Popup/dialog system (info, warning, error) | Complete | `src/Redactor/Popup.cpp` |
| Status bar (line ending, indent style, cursor pos) | Complete | `src/Redactor/StatusBar.cpp` |

### 2.9 Graphics & Rendering

| Feature | Status | Key files |
|---------|--------|-----------|
| SDL3 command-buffer renderer | Complete | `src/Gfx/Graphics.cpp` |
| Resource pack (fonts, icon atlas) | Complete | `src/Gfx/ResourcePack.cpp` |
| Screen cache / dirty-region detection | Complete | `src/Gfx/ScreenCache.cpp` |
| VSync | Complete | `src/Gfx/Graphics.cpp` |

### 2.10 Logging / Diagnostics

| Feature | Status | Key files |
|---------|--------|-----------|
| Thread-safe logging (Info/Error/Warning/Fatal) | Complete | `src/Doctor/Doctor.cpp` |
| Context-based log filtering | Complete | `src/Doctor/Doctor.cpp` |
| Profiling helpers | Complete | `src/Doctor/Doctor.cpp` |

### 2.11 Build System & CI

| Feature | Status | Key files |
|---------|--------|-----------|
| CMake cross-platform build | Complete | `CMakeLists.txt` |
| Amalgam (unity) compilation units | Complete | `src/*/\_amalgam.cpp` |
| GitHub Actions CI (Linux build) | Complete | `.github/workflows/build.yml` |
| Git submodule dependency management | Complete | `.gitmodules` |
| Linux dependency install script | Complete | `misc/get_deps.sh` |

### 2.12 Internal Utilities

| Feature | Status | Key files |
|---------|--------|-----------|
| Arena/scratch allocator | Complete | `src/Basics/ScratchArena.cpp` |
| String buffer / string builder | Complete | `src/Basics/StrBuf.cpp`, `src/Basics/StrBuilder.cpp` |
| Thread-safe message queue | Complete | `src/Basics/MsgQue.cpp` |
| Binary command buffer | Complete | `src/Basics/CmdBuf.cpp` |
| FNV-64 hashing | Complete | `src/Basics/Fnv64.hpp` |
| Filesystem utilities | Complete | `src/Basics/FS.cpp` |

---

## 3. Partial / Work-in-Progress Features

### 3.1 Redo (NOT IMPLEMENTED)

Undo exists (Ctrl+Z) but there is no redo. `TxtActionLog::Undo()` pops actions
from the stack and they are discarded -- there is no redo stack. The README
lists "Undo/Redo" as a feature, but only undo works.

- **Files**: `src/TextEngine/TxtActionLog.cpp`
- **Impact**: High -- redo is a basic editor expectation.

### 3.2 Tree-Sitter Syntax Highlighting

Working for C/C++ and Markdown. Other languages have incorrect mappings:

- **JS/TS**: Declared as `Language::JSTS` but uses the C++ parser and C++
  highlight queries (`src/Ext/Treesitter.cpp:83-86`). Highlighting will be
  wrong for JS/TS-specific syntax.
- **HTML**: Uses the Markdown parser (`src/Ext/Treesitter.cpp:93`), which is
  incorrect.
- **Incremental parsing**: The `Edit` method has a `{/*TODO*/}` body
  (`src/Ext/Treesitter.cpp`). Every edit triggers a full reparse of the buffer.

**Impact**: Medium -- C/C++ users get correct highlighting, others do not.

### 3.3 LSP Integration

Working for `clangd` (C/C++) and `vtsls` (TypeScript). Supports document
lifecycle, incremental edits, diagnostics, and completion requests.

**Implemented**:
- `initialize`, `textDocument/didOpen`, `textDocument/didChange`,
  `textDocument/didClose`, `textDocument/completion`,
  `textDocument/publishDiagnostics`

**NOT implemented** (standard LSP capabilities):
- `textDocument/hover`
- `textDocument/definition` (go-to-definition)
- `textDocument/references` (find references)
- `textDocument/formatting`
- `textDocument/rename`
- `textDocument/signatureHelp`
- `textDocument/codeAction`

**Impact**: High -- go-to-definition alone is critical for an IDE demo.

### 3.4 Autocomplete Popup

LSP completions are fetched and displayed in a popup, but:

- No keyboard navigation of suggestions.
- No insertion on Tab/Enter/click.
- No filtering as you type.
- Display-only -- the popup shows labels but the user cannot accept a completion.

**Files**: `src/TextEngine/Editor.cpp`, `src/Redactor/Redactor.cpp`
**Impact**: High -- autocomplete that cannot be accepted is non-functional.

### 3.5 Integrated Terminal

Functional for basic shell usage. See `doc/terminal-prd.md` for full tracking.

**Working**:
- PTY on Unix, ConPTY on Windows
- VT100/ANSI escape parsing (cursor movement, erase, colors, cursor show/hide)
- Extended key support (arrows, F1-F12, Home/End, Ctrl+key, Alt+key)
- Mouse tracking, bracketed paste
- Scrollback buffer (10,000 lines), mouse wheel scrolling
- Configurable colorscheme, live config reload

**Missing / incomplete**:
- 8-bit and 24-bit color support (TODOs in `VtWindow.cpp:107,109`)
- Copy selected text to clipboard
- Terminal tabs / splits
- Terminal search
- Clickable URLs
- Some CSI `?` mode sequences unhandled (`VtWindow.cpp:208`)
- Scrolling regions not implemented (`VtWindow.cpp:306`)

**Impact**: Medium -- basic usage works; advanced terminal apps (tmux, vim) may
have rendering issues.

### 3.6 Diagnostics Viewer (Doctor Sidebar)

Displays LSP diagnostic messages in the sidebar, but:

- No clickable navigation to the diagnostic location in the editor.
- No inline error markers in the editor gutter or text.
- No severity-based icons or color coding.

**Files**: `src/Redactor/Redactor.cpp`, `src/LSP/LspClient.cpp`
**Impact**: Medium -- diagnostics are visible but not actionable.

### 3.7 Context Menu

Right-click shows a menu with three actions: Save, Save As, Close. Noted as
"work in progress" in the v0.10.0 changelog.

**Files**: `src/Redactor/ContextMenu.cpp`
**Impact**: Low -- functional but minimal.

### 3.8 Action Menu (Command Palette)

Ctrl+P opens a modal with Save, Save As, and Close. No search/filter input.
Noted as "work in progress Ctrl+P like in vscode" in v0.10.0 changelog.

**Files**: `src/Redactor/ActionMenu.cpp`
**Impact**: Medium -- a command palette without search has limited value.

### 3.9 Keyboard Shortcuts System

Shortcuts are parsed and displayed in a sidebar view, but the system is
**not used for actual key dispatch**. All key handling is done via direct SDL
event checks in `Redactor::Event()`. The shortcut registry is informational only.

**Files**: `src/Redactor/Shortcut.cpp`, `src/Redactor/ShortcutView.cpp`
**Impact**: Low for users, medium for maintainability.

### 3.10 Extension System

A scaffold exists that discovers `extensions/` directories and parses
`extension.toml` for the extension name. However:

- No extension code is executed.
- The WASM3 runtime is linked but never called from any source file.
- No extension API is exposed.
- The `extensions/treesitter/Main.cpp` file is empty.

**Files**: `src/Ext/Extension.cpp`
**Impact**: Low for release -- this is future work, not a current feature.

### 3.11 WebAssembly (Emscripten) Build

The web build now compiles successfully (as of March 2026) with Emscripten 5.0.4
after fixes to CMakeLists.txt and platform guards. It produces `redactor.html`,
`.js`, `.wasm`, and `.data` files.

**What works**: All core text editing, rendering, UI, and tree-sitter code
compiles and links. SDL3 and SDL3_ttf are provided via Emscripten ports.

**What is disabled / stubbed**:
- **Terminal**: Stubbed out (`Teletype_Web.cpp`). PTY/subprocess not available.
- **LSP**: Process-based JSON-RPC thread is no-op. No language server support.
- **File dialogs**: `SDL_ShowOpenFileDialog`, `SDL_ShowSaveFileDialog`,
  `SDL_ShowOpenFolderDialog` are guarded out (not available in browser SDL3).
- **SDL3_image**: No Emscripten port. Image loading falls back to `SDL_LoadBMP`,
  so PNG icons will not load (assets are `.png`).

**Runtime status**: Not tested in a browser. Compilation and linking succeed, but
the application likely crashes or shows a blank screen at runtime due to
missing PNG image support (icons) and potentially missing filesystem paths.

**Files**: `CMakeLists.txt`, `src/Terminal/Teletype_Web.cpp`
**Impact**: Low for desktop release, relevant for web strategy.

---

## 4. Requirements Before Release

### 4.1 Critical (Must-have for IDE demo)

| # | Requirement | Current State |
|---|-------------|---------------|
| 1 | **Autocomplete must be functional** -- accept completions via keyboard/click | Display-only, not functional |
| 2 | **Go-to-definition** (`textDocument/definition`) | Not implemented |
| 3 | **Redo** (Ctrl+Shift+Z / Ctrl+Y) | Not implemented |
| 4 | **Fix JS/TS/HTML syntax highlighting** -- use correct parsers | Wrong parsers mapped |
| 5 | **Inline diagnostics** -- show errors in the editor, not just sidebar | Not implemented |
| 6 | **Tree-sitter incremental parsing** -- full reparse on every keystroke will be too slow for large files | TODO in code |

### 4.2 Important (Expected for a credible demo)

| # | Requirement | Current State |
|---|-------------|---------------|
| 7 | **Find / Find-and-replace** (Ctrl+F / Ctrl+H) | Not implemented |
| 8 | **Command palette with search** | Palette exists but has no search |
| 9 | **Hover information** (`textDocument/hover`) | Not implemented |
| 10 | **Diagnostic navigation** -- click diagnostic to jump to location | Not implemented |
| 11 | **Terminal copy-to-clipboard** | Not implemented |
| 12 | **Terminal 8-bit/24-bit color** | TODOs in VtWindow.cpp |

### 4.3 Recommended (Polish items)

| # | Requirement | Current State |
|---|-------------|---------------|
| 13 | Fix `Buffer::Insert` performance (FIXME: SLOW!) | Known issue |
| 14 | Fix `Buffer::GetRange` implementation | Self-described as "atrocious" |
| 15 | Resolve `assert(false && "TODO!")` in Layout.cpp | Crashes on unhandled layout cases |
| 16 | Handle file write errors (`FS.cpp:87` TODO) | Errors silently ignored |
| 17 | CI on macOS and Windows (currently Linux only) | Only Ubuntu in GitHub Actions |
| 18 | Any form of automated testing | Zero test coverage |
| 19 | Shortcut system used for actual dispatch | Currently decorative |

---

## 5. Uncertainties & Open Questions

### Build & Platform

- **[RESOLVED/PARTIAL] The Emscripten/web build compiles and links successfully**
  after fixes (March 2026). However, it has NOT been tested in a browser.
  PNG image loading is broken (SDL3_image has no Emscripten port; BMP fallback
  is used but assets are PNG). Terminal, LSP, and file dialogs are stubbed out.
  No CI validates the web build.

- **[UNCERTAIN] Does the Windows build work end-to-end?**
  ConPTY terminal code exists, Windows batch scripts exist, but CI only
  tests Linux. The README requires "developer mode" on Windows for symlinks,
  suggesting it has been tested, but there is no automated verification.

- **[UNCERTAIN] Does the macOS build work reliably?**
  The changelog mentions a macOS build fix by @Matoo125 (v0.6.0), but CI
  does not test macOS. The current state is unknown.

### Features

- **[UNCERTAIN] Is the LSP auto-restart reliable?**
  The code restarts the LSP thread on crash, but the conditions under which
  this triggers and whether it causes data loss are unclear.

- **[UNCERTAIN] What happens with large files?**
  Buffer operations have known performance issues (FIXME comments). Tree-sitter
  does a full reparse on every edit. There are no benchmarks or file-size limits
  documented.

- **[UNCERTAIN] Is the AI feature planned for the demo release?**
  The README vision lists "Redactor AI: implement AI features @Matoo125" as a
  current workstream. No AI code exists in the codebase. It is unclear whether
  this is expected for the IDE demo or is a separate future milestone.

- **[UNCERTAIN] What is the state of memory safety?**
  The codebase uses manual `malloc`/`realloc`/`free` extensively
  (`doc/MemMgmt.MD` discusses this). No sanitizers or static analysis are
  configured in CI. Potential for leaks and use-after-free, especially in the
  terminal and LSP threads.

- **[UNCERTAIN] Are the TODOs in `Layout.cpp` reachable?**
  Three `assert(false && "TODO!")` exist in the layout engine
  (`Layout.cpp:201,261,307`). If these code paths are hit in production, the
  application will crash. It is unclear whether current UI configurations
  can trigger them.

### Project & Timeline

- **[UNCERTAIN] The README timeline targets Q4 2025 for the IDE demo.**
  It is now Q1 2026. The timeline may need updating, or the demo scope may
  need to be narrowed.

- **[UNCERTAIN] The README describes the language as "C using SDL3"** but the
  codebase is C++20. The README should be updated for accuracy.

---

## 6. Technical Debt

| Area | Issue | Location |
|------|-------|----------|
| Buffer | `Insert` makes unnecessary string copies -- "FIXME: SLOW!" | `Buffer.cpp:240` |
| Buffer | `GetRange` is "atrocious" per inline comment | `Buffer.cpp:248` |
| Layout | Three `assert(false && "TODO!")` for unhandled cases | `Layout.cpp:201,261,307` |
| UI Builder | Hardcoded 4096-element flat array, needs arena allocator | `Builder.cpp:8` |
| Focus system | Linear scan of up to 4096 elements per frame | `UI/Focus.cpp` |
| LSP I/O | Byte-by-byte reading acknowledged as inefficient | `JsonRpc.cpp` |
| LSP header | `sscanf`-based Content-Length parsing noted as fragile | `JsonRpc.cpp` |
| Filesystem | `WriteRawFile` has "Handle errors" TODO | `FS.cpp:87` |
| Filesystem | Symlinks skipped with "hack" comment | `FS.cpp:27` |
| Text engine | Linear scan for cursor-to-screen mapping, should be binary search | `TextEngine.cpp:148` |
| Tree-sitter | Full reparse on every edit (incremental edit is a TODO) | `Treesitter.cpp` |
| Tree-sitter | JS/TS uses C++ parser, HTML uses Markdown parser | `Treesitter.cpp:83-93` |
| Shortcuts | Registry not used for dispatch, purely decorative | `Shortcut.cpp` |
| Doctor | `IterLogs()` does nothing -- "not storing logs" | `Doctor.cpp` |
| Testing | Zero automated tests, no test framework configured | -- |
| CI | Linux-only, no macOS or Windows CI | `.github/workflows/build.yml` |
