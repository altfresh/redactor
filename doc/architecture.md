# Redactor Architecture Overview

Redactor is a modern, lightweight IDE built from scratch in C++20. This guide provides a high-level map of the codebase for new contributors.

## 1. Core Systems

Redactor avoids standard library bloat, instead using custom RAII primitives (like `RefCnt` and `Box`) to manage memory deterministically (see `AGENTS.md` for guidelines). 

The main entry point is `src/Boot/Boot_Redactor.cpp`. It initializes SDL3 and spins up the main `RedactorApp` instance. From there, the app manages multiple `RedactorWindow` instances, which house the UI and Editor state.

## 2. Event Loop & UI (Immediate Mode)

Redactor uses a custom **Immediate Mode GUI** (`src/Gfx/UiBuilder.cpp` and `src/Redactor/Redactor_Views.cpp`). 
Every frame, the UI is reconstructed from scratch based on the current state.

- `RedactorApp::Iterate()` pumps the SDL event queue.
- Events (Mouse, Keyboard, Window) are dispatched down to the active `RedactorWindow`.
- `RedactorWindow::Frame()` recalculates the layout (dock tree, terminal, editor canvas) and renders it using the internal `Gfx` abstraction over SDL3.

## 3. Text Engine (`src/TextEngine/`)

The `Editor` class (`src/TextEngine/Editor.cpp`) handles the core text editing experience. It relies on a high-performance gap buffer (or piece table) implementation to manage text mutations efficiently.

- **Incremental Parsing**: The editor integrates directly with Tree-sitter for robust, real-time syntax highlighting (`src/Ext/Treesitter.cpp`).
- **Undo/Redo**: Managed via a transactional action log (`src/TextEngine/TxtActionLog.cpp`).

## 4. Language Server Protocol (LSP)

Redactor includes a fully-featured LSP client (`src/LSP/`).

- `LspService` spawns language servers (like `clangd` or `ts_server`) as background processes via pipes.
- JSON-RPC messages are serialized/deserialized and handled asynchronously.
- Features like Go-to-Definition, Hover, and Inline Diagnostics query the `LspService` and display results directly in the UI.

## 5. Extensibility

Redactor supports plugins via an embedded **Umka** runtime (statically typed scripting) and WebAssembly (`src/Ext/`). This allows the community to extend the editor without modifying the C++ core.

## 6. Cloud Daemon Mode

Redactor can run headlessly via `redactor --serve --port=9000 --workspace=/path/`. This spins up a WebSocket server (`src/Redactor/RedactorServer.cpp`) that exposes the File System, Git, LSP, and a PTY Terminal, allowing a browser-based frontend to connect and edit files remotely.

