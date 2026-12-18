# Redactor -- Features & Release Readiness

> **Version**: 0.12.0 in `doc/Changelog.MD` (CMake project version 1.0.0)
> **Last audited against the code**: October 2026

This document describes what the code does today. Each entry was checked
against the source, not against older docs. When something here disagrees
with the code, the code wins -- please fix the doc.

---

## Table of Contents

1. [Project Overview](#1-project-overview)
2. [Implemented Features](#2-implemented-features)
3. [Partial Features & Known Gaps](#3-partial-features--known-gaps)
4. [Release Readiness](#4-release-readiness)
5. [Open Questions](#5-open-questions)
6. [Technical Debt](#6-technical-debt)

---

## 1. Project Overview

Redactor is a cross-platform text editor written in C++20 using SDL3. It targets
macOS, Linux, Windows, and WebAssembly (Emscripten). It has a custom
immediate-mode UI, Tree-sitter highlighting, an LSP client, a DAP debugger
client, an integrated terminal emulator, git integration, and plugins written
in Umka (or compiled to WebAssembly).

**Tech stack**: C++20, CMake 3.30+, SDL3/SDL3_ttf/SDL3_image, Tree-sitter,
Umka, wasm3, cJSON, toml-c, xdiff, md4c, SQLite, and IXWebSocket.

**Codebase size**: ~220 source files, ~40,000 lines of C++ in `src/`
(excluding `vendored/`).

For how the pieces fit together, see `doc/architecture.md`.

---

## 2. Implemented Features

### 2.1 Core Text Editing

| Feature | Key files |
|---------|-----------|
| Line-based text buffer, full UTF-8 | `src/TextEngine/Buffer.cpp`, `src/Basics/Utf8.hpp` |
| Selection, clipboard, word/paragraph navigation, line move | `src/TextEngine/Editor.cpp` |
| Undo **and redo** with batch grouping | `src/TextEngine/TxtActionLog.cpp` |
| Multiple cursors | `src/TextEngine/Editor.cpp` |
| Code folding | `src/TextEngine/FoldDetector.cpp` |
| Word wrap (toggle + `word_wrap` setting) | `src/TextEngine/TextEngine.cpp` |
| Auto-closing brackets/quotes (`auto_close_pairs`) | `src/TextEngine/Editor.cpp` |
| Sticky scroll and breadcrumbs (`sticky_scroll`, `breadcrumbs`); blocks from the fold ranges (`Editor::ScopesAt`), no tree-sitter or LSP | `src/TextEngine/EditorScopes.cpp`, `Editor::TextRect` (the text below the bar) |
| Find and replace in the current file (Ctrl+F): match case, whole word, JavaScript-syntax regex over the whole buffer (multi-line), group substitutions | `src/Redactor/RedactorWindow.cpp`, `src/Basics/StringSearch.cpp`, `src/Basics/JsRegex.cpp` (QuickJS engine, 500 ms budget) |
| Replace in Files (preview, then apply; open editors get one undo step) | `src/Redactor/ReplaceInFiles.cpp`, `src/Redactor/SearchView.cpp`, `src/Redactor/Redactor_Views_Sidebar.cpp` |
| Whitespace marks, indent guides (`show_whitespace`, `indent_guides`); editor settings applied to new editors | `src/TextEngine/TextEngine.cpp` (`DrawLineMarks`), `Editor::apply_default_settings` (installed in `src/Redactor/RedactorApp.cpp`) |
| Spellcheck of text files, Markdown prose and code comments (`spellcheck`); user dictionary, suggestions in the quick-fix menu | `src/TextEngine/SpellChecker.cpp`, `src/TextEngine/EditorSpellcheck.cpp` (prose from `TreeSitter::CaptureRanges`), `src/Redactor/RegisterSpellcheckCommands.cpp` |
| Bookmarks: toggle, next/previous, Go to Bookmark, kept with sessions | `Editor::bookmarks` and `_EdShiftBookmarks` in `src/TextEngine/Editor.cpp`, gutter mark in `src/TextEngine/TextEngine.cpp`, commands in `src/Redactor/RegisterEditorCommands.cpp`, `src/Redactor/SessionStorage.cpp` |
| Umka Lessons: a course (exercises.json) as rustlings-style lessons in a sidebar panel; checks run the bundled `umka` | `extensions/umka-lessons/`; bundled course in `courses/umka/` (`scripts/sync-course.sh`); host: `tasks::spawnWithInput` + `"@umka"`, `workspace::readText`/`installCourse`/`openFolder` (`files`), `json.um`, `regex.um` in `src/Ext/` |
| Go to Line (Ctrl+G, the file switcher in line mode) | `src/Redactor/Redactor_Views_Modals.cpp` |
| Hex view for binary files (sniffed from the head, read by page), Reopen as Hex / Text, Go to offset | `src/TextEngine/HexView.cpp`, `DocIsBinary` in `src/TextEngine/DocDetect.cpp`, `FS::ReadFileRange` / `FS::GetFileSize` (also `RemoteVfs`) |
| Duplicate / delete / insert line, delete word, Enter keeps indentation | `src/TextEngine/Editor.cpp`, `src/Redactor/RegisterEditorCommands.cpp` |
| Join lines (Ctrl+J, `editor.action.joinLines`; unbound in the emacs preset) | `src/TextEngine/Editor.cpp` (`JoinLines`), `src/Redactor/RegisterEditorCommands.cpp` |
| Large-file mode (`large_file_threshold`, or a line over `Editor::LONG_LINE_THRESHOLD`): no tree-sitter, folds, change gutter or LSP; long lines drawn and measured only where visible | `src/TextEngine/Editor.cpp` (`_EdCheckLargeFile`), `src/TextEngine/TextEngine.cpp` |
| Save options (`trim_trailing_whitespace`, `insert_final_newline`), `.editorconfig` | `src/TextEngine/Editor.cpp` (`ApplySaveTransforms`), `src/Basics/EditorConfig.cpp`, hooks installed in `src/Redactor/RedactorApp.cpp` |
| Autosave (`autosave`: off / after_delay / on_focus_change) | `src/Redactor/AutoSave.cpp` |
| Vim mode | `src/TextEngine/VimEngine.cpp` |
| Tab/space detection, line-ending detection and normalization, binary file detection | `src/TextEngine/DocDetect.cpp` |

### 2.2 Files, Tabs & Windows

| Feature | Key files |
|---------|-----------|
| Tabs, open/save/save as, dirty-check on close | `src/Redactor/TabView.cpp`, `src/Redactor/EditorController.cpp` |
| Print (Ctrl+Alt+P: an HTML page in a temp file, opened in the browser to print) and Export as HTML; light-theme colors, Markdown rendered by md4c-html | `src/Redactor/Print.cpp` (`RenderPrintHtml`), `RedactorApp::open_url` / `pick_save_path` |
| Native and built-in file/folder pickers | `src/Redactor/RegisterBuiltinCommands.cpp` |
| Fuzzy file switcher (Ctrl+P) | `src/Redactor/RegisterBuiltinCommands.cpp` |
| Command palette with filtering (Ctrl+Shift+P) | `src/Services/CommandRegistry.cpp` |
| Split panes (right/down), drag tabs to reorder or split | `src/Redactor/DockTree.cpp`, `src/Redactor/RedactorWindow.cpp` |
| Multiple windows; move a tab to a new/next window via commands | `src/Redactor/RedactorApp.cpp`, `src/Redactor/RedactorWindow.cpp` |
| File tree: open, drag-and-drop move of files/folders | `src/Redactor/FileTree.cpp` |
| Drop files onto the window to open them | `src/Redactor/RedactorWindow.cpp` |
| Per-zone right-click context menus | `src/Redactor/ContextMenu.cpp` |
| Crash recovery of unsaved buffers, session state | `src/Redactor/CrashRecovery.cpp` |
| Home view, Settings view, Keybindings view | `src/Redactor/HomeView.cpp`, `src/Redactor/SettingsView.cpp`, `src/Redactor/KeybindingsView.cpp` |
| Keyboard shortcuts: every shortcut runs a command from the registry, rebindable in the Keybindings view or `[keybindings]`, with sequences (Ctrl+K Ctrl+W) and presets | `src/Redactor/Keymap.cpp`, `src/Redactor/RedactorWindow.cpp` |

Dragging a tab *out of* its window (onto another window, or onto the desktop
to spawn one) is not implemented -- see #118.

### 2.3 Rendering & Layout

| Feature | Key files |
|---------|-----------|
| Gutter: line numbers, breakpoints, fold chevrons, diagnostics | `src/TextEngine/TextEngine.cpp` |
| Minimap (with selections and conflict markers) | `src/TextEngine/Minimap.cpp` |
| Smooth scrolling | `src/TextEngine/Editor.cpp` |
| Editor font ligatures (toggle in Settings) | `src/Gfx/ResourcePack.cpp` |
| Fallback fonts for characters the UI and code fonts lack (symbols, CJK, monochrome emoji), found among the system's fonts or set in `font_fallback` | `src/Gfx/FontFallback.cpp`, `src/Gfx/ResourcePack.cpp` |
| Light hinting, so text laid out at the base size is as wide when drawn at any UI scale | `src/Gfx/ResourcePack.cpp` |
| Real bold and italic UI faces (bundled IBM Plex Sans Condensed; for another `font_ui`, the files next to it or `font_ui_bold`/`font_ui_italic`), else synthesized | `assets/uifont-*.ttf`, `src/Redactor/RedactorWindow.cpp` |
| Markdown tables drawn as aligned tables in the editor | `src/TextEngine/MdTableParser.cpp`, `src/TextEngine/TextEngine.cpp` |
| CSV table view | `src/TextEngine/TableView.cpp` |
| Status bar: save state, line ending, indent style, Ln/Col, vim mode | `src/Redactor/Redactor_Views.cpp` |
| Borderless window, custom titlebar, hit-test drag/resize, UI zoom (Ctrl+= / Ctrl+-) | `src/Redactor/RedactorWindow.cpp` |
| Custom immediate-mode UI, plus a declarative UI layer for plugins | `src/UI/Builder.cpp`, `src/UI/DeclarativeUi.cpp` |

### 2.4 Syntax Highlighting (Tree-sitter)

Grammars for C/C++, JavaScript/TypeScript, HTML, CSS, SCSS, Python, PHP, SQL,
JSON, TOML, Astro, Bash, Rust, Go, and Markdown (block and inline), with
injections (e.g. CSS
and JS inside HTML). Queries live under `extensions/treesitter/<lang>/`; the
language table is in `src/Ext/Treesitter.cpp`. Edits are applied
incrementally with `ts_tree_edit`; see §3.2 for the remaining cost.

### 2.5 Language Server Protocol

Servers are launched per file extension (`src/Services/LspService.cpp`), each the
first of its alternatives found on PATH:

| Languages | Server |
|-----------|--------|
| C, C++ | clangd |
| JS, TS | vtsls, typescript-language-server |
| Python | pyright, basedpyright, pylsp, jedi-language-server |
| Rust | rust-analyzer |
| Go | gopls |
| Bash | bash-language-server |
| CSS/SCSS/Less, HTML, JSON | vscode-css/html/json-language-server |
| TOML | taplo |
| PHP | intelephense, phpactor |
| Lua, Zig | lua-language-server, zls |

`[lsp.<name>]` tables in `redactor.toml` add servers or change and disable
the built-in ones:

```toml
[lsp.python]                  # a built-in: use this command instead
command = ["basedpyright-langserver", "--stdio"]

[lsp.clangd]
enabled = false

[lsp.elixir]                  # a server of one's own
command = ["elixir-ls"]
extensions = [".ex", ".exs"]
root_markers = ["mix.exs"]   # optional; language_id too
```

Each file's server is started for its project folder, the nearest folder
above it holding one of the server's root markers (`Cargo.toml`, `go.mod`,
`pyproject.toml`, `.git`...), which it gets as `rootUri`/`workspaceFolders`
and working folder; one process per server and folder. The status bar shows
the active file's server, and "(starting)" or "(stopped)" when it isn't
running. `redactor --serve` uses the built-in servers only.

Implemented requests: `didOpen`/`didChange`/`didClose`, `publishDiagnostics`,
`completion` (popup with keyboard navigation and accept), `hover`,
`signatureHelp`, `definition`, `declaration`, `implementation`,
`typeDefinition`, `references`, `rename`, `codeAction`, `formatting`.

Hover (Ctrl+K Ctrl+I) shows the server's documentation as markdown, with
code blocks highlighted (`src/Redactor/MarkdownView.cpp`, shared with the
Agent panel), together with the diagnostics on the cursor's line; the popup
fits its text and scrolls when it's taller than half the window.

Diagnostics are underlined in the text and marked by severity in the gutter.
The Doctor sidebar lists them as plain text (see §3.3), together with
profiling stats and recent log messages.

### 2.6 Debugger (DAP)

Start/continue (F5), stop, restart, step over/into/out, pause, line
breakpoints (F9), and a debugger sidebar. Adapters looked for: `lldb-dap`
(and versioned/`lldb-vscode` names), `debugpy`, `dlv`, and `node`.
Files: `src/DAP/DapClient.cpp`, `src/DAP/DapService.cpp`.

### 2.7 Git

Source Control is the Git extension's panel (`extensions/git/main.um`, a
plugin panel in the activity bar); the native sidebar was removed. The
extension's git calls go through the host API (`src/Ext/GitHost.cpp`) to
`src/Services/GitService.cpp`, which shells out to `git`. Push, pull, fetch and
stash are commands of the extension (`extensions/git/plugin.toml`). Blame and the
gutter diff are still native.

**Pull requests** (sidebar, `src/Redactor/PrView.cpp`, core in
`src/Redactor/PrService.cpp`): the open PRs of the folder's GitHub repository
as stacks, read with the `gh` CLI (`[pr]` in `redactor.toml`: `gh_path`,
`merge_method`, `poll_timeout_s`). A linear stack can be merged bottom first
through GitHub's merge-async API (the only path that works for stacked PRs);
forks, orphans, conflicting and cross-repo PRs are shown as manual. A merge
only starts from the confirmation dialog (`PrConfirm.cpp`), which lists the
exact `gh` commands, offers "Open in terminal" (typed, not run), and is the
only code that can create the `PrConfirmed` token a run requires. Each merge
is pinned to the PR's head commit, so a push after the dialog fails the merge
instead of merging unseen code. The Claude Code bridge offers read-only
`getPullRequests` and `planPrMerge`; no tool merges. Umka plugins get `github.um` (`src/Ext/GithubHost.cpp`): read-only too, behind a manifest permission and a first-use consent popup, with no way to name a command. An ACP agent that runs
`gh` itself is asked about it by the Agent panel's usual permission prompt
(`src/Redactor/AgentView.cpp`).

### 2.8 Diffs, Merge Conflicts & Review

| Feature | Key files |
|---------|-----------|
| Unified diff viewer (`.diff` files, file vs. disk, commit diffs) | `src/TextEngine/Diff.cpp`, `src/TextEngine/DiffVis.cpp` |
| Merge conflict detection with gutter/minimap markers; accept current/incoming/both; next/previous change | `src/TextEngine/MergeConflict.cpp`, `src/TextEngine/ReviewHunks.cpp` |
| 3-pane merge editor (Current \| Result \| Incoming) with per-hunk and accept-all actions | `src/TextEngine/MergeView.cpp`, `src/TextEngine/MergeAlign.cpp` |
| Review Claude's proposed edits in a tab (same hunk model) | `src/TextEngine/ReviewHunks.cpp`, `src/Redactor/ClaudeBridge.cpp` |

### 2.9 Search

- **Search in files** (Ctrl+Shift+F): native recursive search (no `grep`
  subprocess), case-insensitive, skips binary files and symlinks
  (`src/Redactor/SearchView.cpp`). No regex and no replace-in-files.
- **Semantic code search** (from the command palette): SQLite FTS5 (BM25) combined with
  vector similarity. Embeddings use lightweight FNV-1a hash projection
  (`src/Redactor/EmbeddingEngine.cpp`, `src/Redactor/ContextRetriever.cpp`).
  Embeddings are not persisted and search is brute force -- see #110.

### 2.10 AI

- **Inline completions** (ghost text, accept whole or word by word) and
  **edit selection with an instruction**, via `src/Redactor/LlmService.cpp`.
  Providers: `ollama`, `anthropic`, and OpenAI-compatible chat endpoints,
  configured under `[llm]` in `redactor.toml`.
- **Claude Code IDE bridge**: send selection to Claude, receive and review
  its edits (`src/Redactor/ClaudeBridge.cpp`).
- **Agent panel**: chat with a coding agent over the Agent Client Protocol
  (`src/Acp/AcpClient.cpp`, `src/Redactor/AgentView.cpp`). Built in: Claude
  Code (through `@agentclientprotocol/claude-agent-acp`, using the `claude`
  login) and OpenCode (`opencode acp`); `agent_cmd` in `redactor.toml` adds
  any other ACP agent. Streams replies (markdown: headings, lists, code blocks
  with syntax highlighting for the languages the editor has grammars for,
  tables, quotes, links; `src/UI/Markdown.cpp` over md4c) and tool calls;
  links and file references like `main.cpp:12` open in the browser or the
  editor. The prompt is multi-line (Shift+Enter; `src/UI/TextArea.cpp`) with
  Up/Down through earlier prompts, and "Add file" / "Add selection" (or the
  Agent: Add ... to Prompt commands) send the active editor's file or selected
  lines with it, as the editor has them; typing `@` picks any project file to
  attach (and leaves `@path` in the text). Images go as images, shown as
  thumbnails (pasted with Ctrl+V, or an `@`-mentioned .png/.jpg/.gif/.webp, up
  to 5 MB). Typing `/` lists the agent's slash commands (filtered as you type;
  Tab or Enter picks, then shows the command's input hint). History (30 at a
  time, "Show more" for the rest) reopens an earlier session of the folder
  (`session/list` and `session/load`; the agent replays it into the
  transcript). A command the agent ran has "Open in terminal": a new terminal
  tab in its folder with the command typed at the prompt (not run). Offers the
  agent's settings (mode, model, effort...), and reloads open tabs the agent
  edited. An edit the agent asks permission for opens as Accept/Reject hunks
  in a review tab (same hunk model as §2.8): Save allows it, and if hunks were
  rejected or the text changed, the user's version replaces the agent's and
  the agent is told with the next prompt. See §3.10 for gaps.

### 2.11 Integrated Terminal

| Feature | Key files |
|---------|-----------|
| PTY on Unix (`openpty`), ConPTY on Windows | `src/Terminal/Teletype_Unix.cpp`, `src/Terminal/Teletype_Win32.cpp` |
| VT parsing: cursor movement, erase, insert/delete lines and chars, scroll regions, alternate screen, cursor styles | `src/Terminal/VtWindow.cpp` |
| Colors: 16, 256 and 24-bit RGB | `src/Terminal/VtWindow.cpp` |
| Keys: arrows, F1-F12, Home/End/PgUp/PgDn, Ctrl/Alt/Shift combinations | `src/Terminal/TerminalKey.cpp` |
| Mouse reporting (modes 1000/1002, SGR 1006), bracketed paste | `src/Terminal/TerminalUI.cpp` |
| Scrollback (5,000 lines), selection, copy to clipboard, search, clickable URLs | `src/Terminal/TerminalUI.cpp` |
| Terminal tabs with drag-to-reorder | `src/Redactor/RedactorWindow.cpp` |
| Standalone mode: `redactor --terminal [dir]` | `src/Redactor/RedactorApp.cpp` |

Configurable shell (`terminal_cmd`) and 16-color scheme in `redactor.toml`.
While the terminal has the keyboard, keys go to the shell (Ctrl+W, Ctrl+P,
F5...); only Ctrl+Shift and Cmd shortcuts, and the terminal's own (Ctrl+`),
still run commands.

### 2.12 SQLite Explorer

Open a database, browse it, write and run queries in a SQL editor, query
history, export results to CSV or JSON (`src/Redactor/SqliteView.cpp`).

### 2.13 Extensions & Plugins

- **Umka plugins** (`plugin.toml` + `.um` script) can register commands and
  use `editor` and `ui` host modules (`src/Ext/UmkaHostApi.cpp`). Examples:
  `extensions/comment-toggle`, `extensions/sort-lines`,
  `extensions/vim-tutorial`. API reference: `docs/UMKA_PLUGIN_API.md`.
- **WebAssembly plugins**: a plugin whose main script is a `.wasm` file runs
  under wasm3 (`src/Ext/WasmRunner.cpp`). No example plugin ships yet.
- Tree-sitter grammars and highlight queries are packaged as the
  `extensions/treesitter` extension.
- Extensions sidebar with a detail page that shows the extension's
  `README.md` and an Activate/Deactivate button.

### 2.14 Configuration

`redactor.toml`, editable in the Settings view and reloaded live: UI scale,
fonts (with `font_ui_bold`/`font_ui_italic` faces and `font_fallback` fonts), ligatures, theme (including light), editor and terminal color schemes,
tab size, line numbers, minimap, word wrap, auto-close pairs, vim mode,
keybinding preset (standard, sublime, emacs, vim), custom keybindings, LLM
settings, and debug log filtering (`src/Redactor/Config.cpp`).

Two files: the `redactor.toml` Redactor ships holds the defaults and is never
written; the user's own `redactor.toml` (`$XDG_CONFIG_HOME/redactor/`, else
`~/.config/redactor/`; `~/Library/Application Support/Redactor/` on macOS;
`%APPDATA%\Redactor\` on Windows) is read over it and holds only the settings
changed from the defaults. The Settings and Keybindings views save there.

### 2.15 Web Build & Server

- **Web (Emscripten)**: runs in the browser with a preloaded virtual file
  system seeded from `misc/web_workspace`, PNG assets decoded by the browser,
  and an editor-only embed mode (`redactor.html?embed=<name>`). It powers the
  live landing page. Terminal, LSP, DAP, git and AI requests are disabled in
  the browser build.
- **`redactor --serve`**: a WebSocket server exposing file system, git, LSP
  and DAP to a client, with token auth (`src/Redactor/RedactorServer.cpp`,
  design in `doc/server-prd.md`).

### 2.16 Build, CI & Testing

| Feature | Location |
|---------|----------|
| CMake build, unity (`_amalgam.cpp`) compilation units | `CMakeLists.txt` |
| ~480 registered unit tests, each in its own process and temp/home dirs, including property-based fuzzing and a headless runner | `tests/` |
| Local line/branch coverage report of `unit_tests` (gcovr) | `misc/coverage.sh` |
| CI on Linux: build, tests under ASan/UBSan, GUI smoke test under xvfb, coverage report, benchmarks | `.github/workflows/tests.yml`, `.github/workflows/build.yml` |
| macOS and Windows build and test (manual trigger only) | `.github/workflows/platforms.yml` |
| Linux dependency script | `misc/get_deps.sh` |

---

## 3. Partial Features & Known Gaps

### 3.1 Keybindings: what's left

Key presses go through the command registry: each command's default shortcut,
unless `[keybindings]` in `redactor.toml` (written by the Keybindings view and
the presets) says otherwise (`src/Redactor/Keymap.cpp`). What's still missing:

- The Keybindings view records one chord. Sequences (`"Ctrl+K Ctrl+W"`) and
  several shortcuts for one command (`"Ctrl+Tab, Ctrl+PageDown"`) are written
  in `redactor.toml`.
- The editor's own keys (Ctrl+D and Ctrl+Shift+L for multiple cursors, Ctrl+L,
  clipboard, movement) and the text fields' keys aren't commands, so they
  can't be rebound.
- Shortcuts can't start with a plain character key, so the vim preset only
  has vim's Ctrl+W window commands; `:w` and `/` belong to vim mode.
- `redactor --terminal` keeps its own fixed tab keys.
- The older `Shortcut`/`ShortcutView` registry is display-only.

### 3.2 Tree-sitter re-highlights the whole document on every edit

Incremental parsing is wired (`ts_tree_edit` then reparse with the old tree)
and is cheap, but after it the highlight query runs over the whole tree and
every line's highlight data is rebuilt. That accounts for most of the
~17 ms per keystroke measured by the `treesitter_cpp_edit` benchmark on a
4,000-line file. Highlighting only the changed ranges is tracked in #146.
Edit points also pass character columns where tree-sitter expects bytes
(#153).

### 3.3 LSP

- Not implemented: inlay hints and semantic tokens (#144). Symbols are
  done: the outline sidebar, Go to Symbol in Editor and in Workspace (#143).
- The Doctor sidebar lists diagnostics as plain text: entries can't be
  clicked to jump to the location and have no severity icons or colors.
- Formatting exists as a command only; there is no format on save (#141).
- The client keeps one result slot per request kind instead of matching
  responses to requests by id, so a slow response can overwrite a newer one
  (#147).

### 3.4 Search

Search in files has no regex, case-sensitivity or whole-word options, no
include/exclude globs, and no replace across files.

### 3.5 Git

No push, pull, fetch, or stash, and no ahead/behind indicator (#145).

### 3.6 Terminal

- No split terminals and no ligatures: cells are drawn one by one (#142).
- Not handled: CSI `S`/`T` (scroll up/down) and DECCKM (`CSI ? 1 h`,
  application cursor keys). Unhandled sequences are logged as warnings by
  `src/Terminal/VtWindow.cpp`.
- Mouse mode 1003 (any-motion tracking) is not handled; 1000/1002 are.
- Double-width characters (CJK, emoji) take one cell, so they overlap the
  next character.

### 3.7 AI search

Embeddings are recomputed on every startup and searched by brute force.
Next steps (persisting embeddings in SQLite, then approximate nearest-neighbor
search) are tracked in #110.

### 3.8 Multi-window

Moving a tab between windows works only through commands; dragging a tab out
of a window does not (#118). Each window loads its own copy of fonts and
icons (#121).

### 3.9 Web build

On its own the browser build has no terminal, LSP, DAP, git, or AI. The build
with threads (`-DREDACTOR_WEB_THREADS=ON`) connects to a `redactor --serve`
for them: opened as `redactor.html#connect=<server url>`, it shows the
server's folder. Checked in headless Chromium against a local server: the file
tree, opening and saving a file, git status, a terminal, and completions (from
typescript-language-server). Not checked: debugging, reconnecting after the
connection drops, other browsers. In that mode creating, renaming and deleting
files from the file tree don't reach the server (they use `std::filesystem`,
not `FS`), and saves go as base64 in JSON, not as binary frames. See
`docs/user/installation.md` and `src/Services/WebSocketThread.hpp`.

The server can listen beyond loopback (`--host=`), take its token from
`REDACTOR_SERVER_TOKEN` or `--token-file=`, answers `GET /health`, and stops
cleanly on SIGTERM. Checked: the page, the socket and `/health` through a
reverse proxy on one origin (a Node `http-proxy`, in headless Chromium). The
socket has no TLS of its own. `cloud/Dockerfile` (two stages, SDL from
`vendored/` without display backends) has not been built: its cmake options
were built and run outside Docker only.

### 3.10 Agent panel

Markdown has no images, code blocks are highlighted only when the fence names
a language with a grammar (§2.4). ACP client terminals (`terminal/*`) aren't offered: neither built-in
agent uses them (both run commands themselves). Edit reviews cover one file
per request, and need the agent's snippet to appear exactly once in the file;
otherwise only the panel's Allow/Reject buttons are offered. Edits made
without asking (Accept edits mode, "allow all") aren't reviewed. Both built-in
agents edit the disk themselves, so they don't see unsaved changes; agents
that use the client's `fs/*` methods do.

---

## 4. Release Readiness

The items the previous version of this doc listed as release blockers --
redo, accepting completions, go-to-definition, JS/TS/HTML highlighting,
diagnostics in the editor, find/replace, command palette search, hover, terminal
copy and 24-bit color -- are all implemented.

Remaining before a public release:

| Item | Status |
|------|--------|
| Custom keybindings and presets actually applied (§3.1) | Done (#152) |
| macOS/Windows CI running automatically | Manual only (#149) |
| Symbol navigation (§3.3) | Done (#143) |
| More language servers, or a setting to add them (§2.5) | Done |

---

## 5. Open Questions

- **Do the Windows and macOS builds work end to end?** `platforms.yml` builds
  and tests both, but only when someone starts it by hand, so breakage can go
  unnoticed between runs.
- **How do very large files behave?** With word wrap on, mapping between
  cursor and screen positions walks every wrap row (§6), and tree-sitter
  copies the buffer on every edit (§3.2). Neither has been profiled on
  large files.
- **Should the web build talk to `redactor --serve`?** That would bring git,
  LSP and the terminal to the browser, and overlaps with remote development
  (#129).

---

## 6. Technical Debt

| Area | Issue | Location |
|------|-------|----------|
| Tree-sitter | Whole-document re-highlight per edit | `src/Ext/Treesitter.cpp` (#146) |
| LSP client | One result slot per request kind, no request-id matching | `src/LSP/LspClient.cpp` (#147) |
| LSP I/O | Message headers are read one byte at a time, polling with `SDL_Delay(1)` | `src/Rpc/JsonRpc.cpp` |
| Text engine | Cursor/point to screen mapping scans all wrap rows linearly; rows are ordered, so binary search would do | `src/TextEngine/TextEngine.cpp` |
| Large files | `RedactorWindow.cpp` (~3.4k lines), `Redactor_Views.cpp` (~3.0k), `Editor.cpp` (~2.5k) | #148 |
| Shortcuts | `Shortcut`/`ShortcutView` registry is display-only and duplicates the command registry's `default_shortcut` | `src/Redactor/Shortcut.cpp` |
