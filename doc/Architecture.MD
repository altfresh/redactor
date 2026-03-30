# Architecture

## Overview

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                                Redactor (Main App)                          │
│  ┌──────────────┐  ┌──────────────┐  ┌──────────────┐  ┌─────────────────┐ │
│  │  FileTree    │  │  StatusBar   │  │  ShortcutView│  │  EditorController│ │
│  │  Sidebar     │  │              │  │              │  │  (Tab Manager)  │ │
│  └──────────────┘  └──────────────┘  └──────────────┘  └─────────────────┘ │
└─────────────────────────────────────────────────────────────────────────────┘
           │                        │                         │
           ▼                        ▼                         ▼
┌─────────────────────┐  ┌─────────────────────┐  ┌─────────────────────────┐
│    TextEngine       │  │       LSP           │  │       Terminal          │
│  ┌───────────────┐  │  │  ┌───────────────┐  │  │  ┌───────────────────┐  │
│  │ Editor        │  │  │  │ LspService    │  │  │  │ TerminalUI        │  │
│  │ Buffer        │  │  │  │ LspClient     │  │  │  │ Teletype          │  │
│  │ TextView      │  │  │  │ JsonRpc       │  │  │  │ VtWindow           │  │
│  │ TextLayout    │  │  │  └───────────────┘  │  │  └───────────────────┘  │
│  │ Treesitter    │  │  └─────────────────────┘  │  └─────────────────────────┘
│  └───────────────┘  │                          │
└─────────────────────┘                          │
           │                                     │
           ▼                                     ▼
┌─────────────────────────────────────────────────────────────────────────────┐
│                              RedUI (Shared Library)                          │
│  ┌──────────────┐  ┌──────────────┐  ┌──────────────┐  ┌─────────────────┐ │
│  │   Gfx        │  │   UI         │  │  Components  │  │   Basics        │
│  │  Graphics    │  │  Builder     │  │  Button      │  │   Types         │
│  │  ScreenCache │  │  Layout      │  │  Popup       │  │   Math          │
│  │  ResourcePack│  │  Focus       │  │  TabView     │  │   StrBuf        │
│  └──────────────┘  └──────────────┘  │  ContextMenu │  │   Mem           │
│                                      │  ActionMenu │  └─────────────────┘
│                                      └──────────────┘
└─────────────────────────────────────────────────────────────────────────────┘
           │
           ▼
┌─────────────────────────────────────────────────────────────────────────────┐
│                            External Dependencies                            │
│  ┌─────────┐  ┌─────────────┐  ┌──────────────┐  ┌─────────────────────┐   │
│  │  SDL3  │  │ tree-sitter │  │    cJSON     │  │   toml              │   │
│  └─────────┘  └─────────────┘  └──────────────┘  └─────────────────────┘   │
└─────────────────────────────────────────────────────────────────────────────┘
```

## Module Descriptions

### Redactor (Main Application)

**Entry Point:** `src/Boot/Boot_Redactor.cpp`

The main application orchestrator using SDL3's callback-based main loop.

| Component | File | Description |
|-----------|------|-------------|
| Redactor | `Redactor.cpp` | Main app class, owns all subsystems |
| EditorController | `EditorController.cpp` | Manages multiple Editor instances (tabs) |
| FileTree | `FileTree.cpp` | File browser sidebar |
| Config | `Config.cpp` | Loads/saves `redactor.toml` |
| ShortcutView | `ShortcutView.cpp` | Keyboard shortcuts overlay (Ctrl+P) |

---

### TextEngine

**Purpose:** Core text editing functionality

| Component | File | Description |
|-----------|------|-------------|
| Editor | `Editor.cpp` | Single file editor with cursor, selection, view |
| Buffer | `Buffer.cpp` | Text storage with gap buffer optimization |
| TextView | `TextEngine.cpp` | Viewport management, scrolling |
| TextLayout | `TextLayout.cpp` | Line wrapping, text rendering |
| BufferRangeIter | `BufferRangeIter.hpp` | Efficient buffer iteration |
| TxtActionLog | `TxtActionLog.cpp` | Undo/redo action tracking |
| Segmenter | `Segmenter.cpp` | UTF-8/word/line segmentation |
| DocDetect | `DocDetect.cpp` | Language detection by file extension |
| TableView | `TableView.cpp` | CSV/table editing mode |
| Diff | `Diff.cpp` | Diff algorithm |
| DiffVis | `DiffVis.cpp` | Diff visualization |

**Key Design:** Editor owns Buffer, TextView, DocInfo. Creates new Editor per file.

---

### LSP (Language Server Protocol)

**Purpose:** IDE features via clangd/vtsls

| Component | File | Description |
|-----------|------|-------------|
| LspService | `LspService.cpp` | Global LSP service, spawns language servers |
| LspClient | `LspClient.cpp` | Per-file LSP client connection |
| JsonRpc | `JsonRpc.cpp` | JSON-RPC message protocol |
| JsonWriter/Reader | `JsonWriter.cpp`, `JsonReader.cpp` | JSON serialization |

**Key Design:** LspService is a singleton. Each Editor has its own LspClient for document state.

---

### Terminal

**Purpose:** Embedded terminal emulator

| Component | File | Description |
|-----------|------|-------------|
| TerminalUI | `TerminalUI.cpp` | Terminal widget UI |
| Teletype | `Teletype.cpp` | Cross-platform PTY (Unix/Win32) |
| VtWindow | `VtWindow.cpp` | Virtual terminal state |
| TermColor | `TermColor.cpp` | ANSI color parsing |

---

### Ext (Extensions)

**Purpose:** Language support and highlighting

| Component | File | Description |
|-----------|------|-------------|
| TreeSitter | `TreeSitter.cpp` | tree-sitter binding for syntax highlighting |
| HighlightScopes | `HighlightScopes.cpp` | Scope-based syntax highlighting |
| Extension | `Extension.cpp` | Extension host (planned) |

---

### RedUI (Shared Library)

**Purpose:** Reusable UI components

| Component | Description |
|-----------|-------------|
| Gfx/Graphics | SDL2D rendering primitives |
| Gfx/ScreenCache | Double-buffering optimization |
| Gfx/ResourcePack | Font/image loading |
| UI/Builder | Immediate-mode UI builder |
| UI/Layout | Layout system |
| UI/Focus | Focus management |
| Components/* | Button, Popup, TabView, ContextMenu, ActionMenu, StatusBar |
| Basics/* | Types, Math, StrBuf, Mem (utilities) |

---

### Basics / Structures

**Purpose:** Low-level utilities

| Component | Description |
|-----------|-------------|
| Basics/Types | Integer types (I32, U64, etc.) |
| Basics/Math | Vector2f, Rect, math helpers |
| Basics/StrBuf | String buffer |
| Basics/MsgQue | Message queue |
| Basics/CmdBuf | Command buffer |
| Basics/FS | File system operations |
| Structures/StringTable | String interning |

---

### Doctor

**Purpose:** Developer diagnostics panel (shows clangd diagnostics)

---

## Dependency Flow

```
Lower Layer (Utilities)
    │
    ▼
RedUI ─────────────────────────────────────────┐
    │                                          │
    ▼                                          ▼
TextEngine   ◄──────────────┐          Terminal
    │                      │
    ▼                      │
LSP ◄──────────────────────┘
    │
    ▼
Redactor (Main)
```

**Key Insight:** TextEngine depends on LSP but Terminal is independent. Redactor orchestrates everything.

## Design Patterns

### 1. Transient Objects (Preferred)
Per `Findings.MD`: Prefer creating new instances over "management" functions.
- One Editor per file (not reusing)
- New Layout for each render

### 2. Immediate-Mode UI
RedUI uses immediate-mode `GfxBuilder` for rendering.

### 3. Gap Buffer
Buffer uses gap buffer for efficient insertions.

### 4. SDL3 Callbacks
Main loop uses SDL3's callback entry points (`SDL_AppInit`, `SDL_AppIterate`, `SDL_AppEvent`).

---

## Potential Architecture Improvements

### 1. Modular Build System
**Issue:** Single `redactor` executable mixes all modules.

**Suggestion:** Consider library targets:
```
libtextengine.a  (TextEngine + Basics)
libredui.a       (RedUI)
libterminal.a    (Terminal)
redactor         (Main app linking all)
```

Benefits: Faster incremental builds, clearer boundaries.

### 2. Unified Buffer Abstraction
**Issue:** Terminal (VtWindow) and Editor (Buffer) both manage text buffers separately.

**Suggestion:** Extract common `TextBuffer` base class or share implementation.

### 3. Event Bus
**Issue:** Components communicate via direct references (`EditorController` → `Editor`).

**Suggestion:** Consider event bus for looser coupling:
- `EventBus::Publish(FileOpened{filename})`
- `Editor::Subscribe<FileOpened>(...)`

### 4. Plugin System
**Issue:** Ext/Extension is minimal. TreeSitter is hardcoded.

**Suggestion:** Formalize extension API:
```
struct ExtensionAPI {
  virtual void Activate() = 0;
  virtual std::vector<Completion> GetCompletions(DocInfo&) = 0;
  virtual HighlightRanges GetHighlights(DocInfo&) = 0;
};
```

### 5. Configuration Refactor
**Issue:** `Config` is monolithic. Terminal, UI, Editor settings mixed.

**Suggestion:** Sub-configs:
```
Config.Terminal.cmd
Config.Editor.tab_size
Config.UI.theme
```

### 6. Memory Management
Per `MemMgmt.MD`: Consider arena allocator for:
- Allocations in TextEngine (many small allocations)
- Reduce fragmentation

### 7. Async I/O
**Issue:** File I/O is synchronous.

**Suggestion:** Use `std::jthread` or async I/O for:
- Large file loading
- File tree scanning

---

## File Organization

```
src/
├── Basics/           # Utilities (Types, Math, Strings, FS)
├── Boot/             # Entry point (SDL3 callbacks)
├── Structures/       # Data structures (StringTable)
├── Doctor/           # Diagnostics panel
├── Ext/              # Extensions (TreeSitter, highlighting)
├── Gfx/              # Rendering (Graphics, ScreenCache, Resources)
├── LSP/              # Language Server Protocol
├── Redactor/         # Main app (Tabs, FileTree, Config)
├── Terminal/         # Embedded terminal
├── TextEngine/       # Core editor (Buffer, Editor, TextView)
└── UI/               # UI (Layout, Builder, Focus)
```
