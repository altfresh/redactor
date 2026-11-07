# Redactor Architecture Overview

Redactor is a modern, lightweight IDE built from scratch in C++20. This guide provides a high-level map of the codebase for new contributors. For a component diagram, see [Architecture Diagram](architecture-diagram.md).

## 1. Core Systems

Redactor avoids standard library bloat, instead using custom RAII primitives (like `RefCnt` and `Box`) to manage memory deterministically (see `AGENTS.md` for guidelines). 

The main entry point is `src/Boot/Boot_Redactor.cpp`. It initializes SDL3 and spins up the main `RedactorApp` instance. From there, the app manages multiple `RedactorWindow` instances, which house the UI and Editor state.

## 2. Event Loop & UI (Immediate Mode)

Redactor uses a custom **Immediate Mode GUI**. The UI toolkit lives in `src/UI/` (`Builder`, `Layout`, `Focus`), and the editor's views live in `src/Redactor/` (`Redactor_Views*.cpp`, `RedactorWindow*.cpp`). Rendering goes through `src/Gfx/`.
Every frame, the UI is reconstructed from scratch based on the current state.

- `RedactorApp::Iterate()` pumps the SDL event queue.
- Events (Mouse, Keyboard, Window) are dispatched down to the active `RedactorWindow`.
- `RedactorWindow::Frame()` recalculates the layout (dock tree, terminal, editor canvas) and renders it using the internal `Gfx` abstraction over SDL3.

## 3. Text Engine (`src/TextEngine/`)

The `Editor` class (`src/TextEngine/Editor.cpp`) handles the core text editing experience. `Buffer` (`src/TextEngine/Buffer.hpp`) stores the text as a `std::vector` of lines, and each line caches its pixel width so an edit only re-measures the lines it touched.

- **Incremental Parsing**: The editor integrates directly with Tree-sitter for real-time syntax highlighting (`src/Ext/Treesitter.cpp`).
- **Undo/Redo**: Managed via a transactional action log (`src/TextEngine/TxtActionLog.cpp`).
- **Modes and views**: Vim bindings (`VimEngine.cpp`), CSV editing, diff and merge views, and review hunks for agent edits.

## 4. Language Server Protocol (LSP)

Redactor includes an LSP client (`src/LSP/`).

- `LspService` (`src/Services/LspService.cpp`) spawns language servers (like `clangd` or `ts_server`) as background processes via pipes.
- JSON-RPC messages are serialized/deserialized and handled asynchronously (`JsonRpc`, `JsonReader`, `JsonWriter`).
- Features like Go-to-Definition, Hover, and Inline Diagnostics query the `LspService` and display results directly in the UI.

## 5. Debugging, Git, and Agents

- **DAP**: `DapService` (`src/DAP/`) drives debug adapters for breakpoints, stack frames, and variables.
- **Git and PRs**: `GitService` (`src/Services/GitService.cpp`) backs the source control sidebar. `GitHost` and `GithubHost` (`src/Ext/`) back the Pull Requests view, which uses `gh`.
- **Agent panel**: `AcpClient` (`src/Acp/`) speaks the Agent Client Protocol to a coding agent such as Claude Code or OpenCode. `ClaudeBridge` (`src/Redactor/ClaudeBridge.cpp`) connects the agent to the editor. Agent edits appear as accept/reject hunks.

## 6. Extensibility

Redactor supports plugins via embedded runtimes in `src/Ext/`: **Umka** (statically typed scripting), **Lua**, **QuickJS**, and **WebAssembly** (wasm3). Each runner has a host API that exposes editor features to plugins. Plugins can add commands, panels, and toasts without modifying the C++ core.

## 7. Cloud Daemon Mode

Redactor can run headlessly via `redactor --serve --port=9000 --workspace=/path/`. This spins up a WebSocket server (`src/Redactor/RedactorServer.cpp`) that exposes the File System, Git, LSP, DAP, and a PTY Terminal, allowing a browser-based frontend to connect and edit files remotely. Each connection gets its own `LspService`, and `RemoteClient` and `RemoteLspBridge` (`src/Services/`) handle the remote side.

## 8. Threads and the Main Inbox

Work that can block (file I/O, child processes, network) runs off the UI thread. `AsyncJobPool` (`src/Basics/AsyncJobPool.cpp`) runs those jobs on worker threads. Results come back to the UI thread through `MainInbox` (`src/Basics/MainInbox.cpp`), which the app polls each frame. Code that touches UI or editor state must run on the main thread, and `MainInbox::AssertMainThread()` checks this in debug builds.

Several paths still have their own way back to the main thread: `MsgQue` polling, `AsyncJobPool` callbacks, `RemoteLspBridge`'s inbox, and `RemoteClient`'s blocking `Call`. Consolidating them is planned in `docs/dev/refactoring-roadmap.md` (track 6).

## 9. Terminal (`src/Terminal/`)

An embedded terminal emulator, separate from the editor. `VtWindow` and `TerminalUI` handle the VT state (cells, modes, scrollback) and drawing. `Teletype` is the platform layer: one class with Unix, Win32, Web and Wasm backends. Terminal tabs and selection live in the terminal UI, and the same terminal runs in the `--serve` mode through the PTY route.

## 10. Build Layout

- The core is one `redactor_core` object library, built from each module's sources gathered into a single `_amalgam.cpp` (a unity build). Because of this, a new `.cpp` file has to be added to its module's list, or it won't be compiled. Compiler warnings from the amalgam files point at `_amalgam.cpp` paths.
- `redactor` is the app executable, and `unit_tests` is the test runner. Run `unit_tests --test=<name>` to run one test, or `--list` to see them all.
- Vendored libraries are built as static libraries under `vendored/`. Warnings in vendored code are silenced per target in `CMakeLists.txt`, not by editing the sources.
- The `build-asan`, `build-coverage` and `build-wasm` directories hold alternative configurations.

---
