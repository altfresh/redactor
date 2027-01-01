# Redactor

![Redactor](misc/screenshot.png)

Redactor is a blazingly fast, lightweight text editor written in C++20 using SDL3. It features a custom immediate-mode UI, custom RAII memory primitives, embedded Umka and Lua scripting, and a built-in terminal. It is designed to be highly extensible, cross-platform, and an excellent codebase for learning systems programming and editor architecture.

## Highlights

- **Editing:** multiple cursors, split panes, a fuzzy file switcher (`Ctrl+P`), a command palette (`Ctrl+Shift+P`), Vim mode, and tree-sitter highlighting for many languages.
- **Language servers:** completion, hover, go to definition, rename, code actions, diagnostics, format on save, and progress in the status bar. Servers start automatically when installed and can be configured in `redactor.toml`.
- **Terminal:** a full terminal emulator with tabs, 24-bit color, and scrollback search.
- **Git and pull requests:** a source control sidebar for staging, committing, diffs, history, and blame, plus a Pull Requests sidebar that shows GitHub stacks and can merge a linear stack (via `gh`).
- **Agent panel:** work with a coding agent over the Agent Client Protocol. Claude Code and OpenCode are built in, and any other ACP agent can be added. Agent edits show up as accept/reject hunks in a review tab.
- **Database tools:** built-in SQLite database explorer and interactive query scratchpad with table schema inspection, CSV/JSON/SQL export, and instant file association for `.db` and `.sqlite` files.
- **Plugins:** Umka and Lua plugins can add commands, panels, and toasts, with permissions granted per plugin.
- **Platforms:** Linux, Windows, macOS, a web build, and an Android app.

See [Editor Features](docs/user/features.md) for the full list.

## Building & Running

Clone the submodules.
```
git submodule update --init --recursive
```

>[!WARNING]
> On Windows you'll need to enable [developer mode](https://learn.microsoft.com/en-us/windows/apps/get-started/enable-your-device-for-development), for some reason making a symlink requires this enabled. 

>[!NOTE]
> QuickJS doesn't build on Windows, so it's off there by default (`-DREDACTOR_QUICKJS=OFF`). Without it, JavaScript plugins don't load and regex search in the find bar is unavailable.

>[!NOTE]
> On linux, you will need to install SDL3, SDL3_image, and SDL3_ttf.
>   - On Ubuntu or Debian, run `sudo apt-get install libsdl3-dev libsdl3-ttf-dev libsdl3-image-dev`
>   - If that didn't work, run `misc/get_deps.sh`, this will build and install SDL3 on your system. 

Use Cmake to build the project.

```bash
mkdir build
cd build
cmake ..            # defaults to an optimized RelWithDebInfo build
cmake --build .
```

For a debug build (no optimizations, useful when stepping in a debugger), pass
`-DCMAKE_BUILD_TYPE=Debug` to the `cmake ..` step.

### Command-line options

- `redactor [file-or-dir]` opens the editor, with the given file or folder.
- `redactor --terminal [dir]` opens only the terminal, without the editor. Ctrl+Shift+T opens a tab, Ctrl+Shift+W closes one, Ctrl+PageUp/PageDown switch between them, and every other key goes to the shell. The window closes when its last shell exits.
- `redactor --desktop [dir]` opens a fullscreen window without a title bar, starting on a terminal you can split into more terminals and files. See [Desktop mode](docs/user/features.md#desktop-mode).
- `redactor --agent [dir]` opens only the agent panel.
- `redactor --sqlite [db-file-or-dir]` opens directly into the SQLite database explorer and query editor.

## Building for Web

```bash
mkdir build-web
cd build-web
emcmake cmake ..
emmake make
```

```bash
firefox redactor.html
```

## Other Targets

- **Android:** see [android/README.md](android/README.md) for the SDL3 Native Activity app and NDK setup.
- **Cloud IDE:** see [cloud/README.md](cloud/README.md) for running `redactor --serve` in Docker, one workspace per container.

## Documentation

Our documentation is organized by target audience in the `docs/` folder:

### 📖 User Guide
- [Features](docs/user/features.md)

### 🔌 Plugins & Extensions
- [Umka Plugin API Reference](docs/plugins/umka-api.md)
- [Tutorial: Writing your first Plugin](docs/plugins/tutorial.md)

### 🛠️ Core Development (Contributors)
- [Contributing Guide](docs/dev/contributing.md)
- [Architecture](docs/dev/architecture.md)
- [Memory Management](docs/dev/memory.md)
- [Design System & UI Component Library](docs/dev/design-system.md)
- [Public & Private API Design](docs/dev/public-private.md)

### 📋 Internal & Planning
- [Project Status & Readiness](docs/internal/status.md)
- [Server PRD](docs/internal/server-prd.md)
- [Cloud IDE Plan](docs/internal/cloud-ide-plan.md)
- [Terminal PRD](docs/internal/terminal-prd.md)
- [Research Findings](docs/internal/findings.md)

