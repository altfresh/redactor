# Changelog

All notable changes to this project will be documented in this file.

## [Unreleased]

### Added
- **Terminals in split panes**: a terminal can be a tab of the editor area, in any pane (`Ctrl+Alt+Enter` to the right, `Ctrl+Shift+Alt+Enter` below). See `docs/user/features.md`.
- **`redactor --desktop [dir]`**: a fullscreen window without a title bar, starting on Home with a **New Terminal** button, to use as a home screen on top of a window manager. It doesn't read the folder's tree, so it starts at once in a home folder, and it runs natively on Wayland.
- **An unfocused terminal's block cursor is an outline**, so the filled one shows where typing goes.
- **Hacker theme**: green phosphor on black (`theme = "hacker"`).
- **Redactor for a team on one server**: `cloud/team/team-ide` gives each person a Linux account, a `redactor --serve` with memory and CPU limits, and a password-protected HTTPS address through Caddy. See `cloud/team/README.md`.

### Security
- **Creating, renaming, copying and deleting in the workspace can't be led outside it**: `redactor --serve` now does these from an open handle on the workspace folder, not by name. A repository that swaps a folder for a symlink while a delete is under way can no longer make the server delete, move or copy files outside the workspace. Deleting a folder walks it without following links, symlinks are copied as links, and a rename never replaces what is already at the new name.
- **Language servers and debuggers can't make the editor allocate what they name**: a message's `Content-Length` is held to 256 MiB, its header to 64 KiB, and memory grows only as bytes arrive. Before, a server that sent `Content-Length: 99999999999` made the editor try to allocate it at once and crash. A server that breaks the framing (too long, negative or not a number) is stopped and shown as exited. Newline-framed agents get the same 256 MiB limit per line.
- **`redactor --serve` checks the Origin of browser connections**: a web page from another site can no longer open the server's socket through the visitor's browser, even before the token is checked. By default only pages served from this machine (`http(s)://127.0.0.1`, `localhost` or `[::1]`, any port) may connect; `--allow-origin=<origin>` (repeatable, or comma-separated in `REDACTOR_SERVER_ALLOWED_ORIGINS`) lists the origins instead, for a page served from its own domain. Others are closed with 4003. Native clients such as `--connect` are unaffected. A malformed origin stops the start. (#649)
- **Auth tokens stay out of the log**: the Claude Code bridge no longer logs the expected token when it rejects a connection, and no longer prints the `x-claude-code-ide-authorization` header it receives. It compares tokens in constant time, like `redactor --serve`. (#646)
- **Lockfiles are private**: `~/.claude/ide/<port>.lock` and `~/.redactor/server/<port>.lock`, which hold the auth token, are now created readable by their owner only (0600, from the moment they exist), and their folders are made 0700. Before, they followed the umask, usually 0644, so other users on the machine could read the token. Windows is unchanged. (#646)
- **The Claude Code bridge requires its auth header**: a connection without `x-claude-code-ide-authorization` was accepted; it is now closed with 4001, like a wrong token. Claude Code always sends the header. (#647)
- **The token is read only from the `token` query parameter**: `redactor --serve` and the `--connect` client took the token from the first `token=` anywhere in the URL, so `?notatoken=...` or a path containing `token=` counted. Only a parameter named exactly `token`, given once, counts now. (#648)

### Fixed
- **File tree operations reach the server in the browser**: creating a folder, renaming, moving, copying and deleting in the file tree of a connected web build changed only the browser's own filesystem, as did dropping a file on the window. They go through `FS` and new `fs.createDir`, `fs.rename`, `fs.copy` and `fs.remove` calls now; a symlink is acted on itself, and the server refuses its workspace folder and anything outside it.

## [1.0.0] - 2026-12-19

### Added
- **A deployable `redactor --serve`**: `--host=<address>` listens beyond 127.0.0.1 (for a container; put a TLS proxy in front), the token can be chosen with `REDACTOR_SERVER_TOKEN` or `--token-file=<path>` (at least 16 characters, letters, digits and `-._~`; an unusable one stops the start), and `GET /health` on the server's port answers `200 ok` without a token. `cloud/Dockerfile` is now two stages on Debian 13: it builds SDL from the pinned `vendored/` submodules without display backends, and the runtime image has git, clangd, typescript-language-server and pyright, and runs as a non-root user under tini. `cloud/docker-compose.yml` is one workspace with a required token, published on 127.0.0.1. See `cloud/README.md`.
- **The browser build opens a server's folder**: built with `-DREDACTOR_WEB_THREADS=ON` and opened as `redactor.html#connect=ws://host:port/?token=...`, the web build shows the folder of a `redactor --serve`, with its files, git status, language servers and terminals. The WebSocket runs on a worker thread of its own (`src/Services/WebSocketThread.cpp`); `scripts/serve_web.py` serves the page with the headers a threaded build needs. See `docs/user/installation.md`.
- **Plugin sidebar panels and `storage.um`**: a plugin can declare a `[[panels]]` view in the sidebar, built with `ui.um` and clickable through `panel.um`, and keep its own files under `.redactor/plugins/<plugin>/` with `storage.um` (manifest `permissions = ["storage"]`). `extensions/kanban` is a board built on both: cards come from the editor selection, and buttons move and delete them. See `docs/plugins/umka-api.md`.
- **Pull Requests sidebar**: the open PRs of the folder's GitHub repository as stacks (via `gh`), with draft/checks/conflict badges, a merge plan, and a merge of a linear stack through GitHub's merge-async API after a confirmation that shows the exact commands. `getPullRequests` and `planPrMerge` are read-only tools of the Claude Code bridge. Plugins can read pull requests through the new `github.um` module (manifest `permissions = ["github"]` plus the user's consent; `extensions/pr-stack` uses it). Settings under `[pr]`. See `doc/Features.md`.
- **Full Vim tutorial**: the Vim Tutorial plugin now teaches every command of Vim mode in nine chapters (motions, operators, counts, search, text objects, Visual mode, macros, `:` commands), and each exercise is checked against the Vim engine by a test.
- **Agent panel** (#158–#171): a sidebar panel to work with a coding agent over the Agent Client Protocol (`src/Acp/AcpClient.cpp`, `src/Redactor/AgentView.cpp`). Claude Code (through `@agentclientprotocol/claude-agent-acp`) and OpenCode (`opencode acp`) are built in; `agent_cmd` in `redactor.toml` adds any other ACP agent.
  - Streams replies, thinking, plans and tool calls; pickers for the agent and its settings (mode, model, effort...).
  - Edits the agent asks permission for open as Accept/Reject hunks in a review tab; a changed or partly rejected edit replaces the agent's version and the agent is told (#159).
  - Replies render as markdown (`src/UI/Markdown.cpp` over md4c), with syntax-highlighted code blocks; links and file references like `main.cpp:12` open in the browser or editor (#160, #165).
  - Multi-line prompt (`src/UI/TextArea.cpp`; Shift+Enter) with Up/Down through earlier prompts (#161).
  - Slash commands popup on `/` (#162); History reopens earlier sessions of the folder, 30 at a time (#163, #170).
  - "Open in terminal" on the agent's commands: a terminal tab with the command typed, not run (#164).
  - Attachments: the active file or selection, any project file by `@` mention, and images (pasted or mentioned), with thumbnails (#167–#169, #171).
  - Open tabs reload after the agent edits their file on disk.
- **Bash, Rust and Go highlighting** in the editor and in reply code blocks, from the official tree-sitter grammars (submodules; run `git submodule update --init`) (#166).
- **Custom keybindings and presets now apply** (#173, closes #152): key presses run commands through the command registry, with each command's default shortcut unless `[keybindings]` in `redactor.toml` overrides it (`src/Redactor/Keymap.cpp`).
  - Shortcut sequences (`Ctrl+K Ctrl+W`) and several shortcuts per command (`"Ctrl+Tab, Ctrl+PageDown"`); the status bar shows a half-typed sequence.
  - New commands: Find and Replace, Undo/Redo, Zoom In/Out/Reset (Ctrl+0), Next/Previous Tab, Go Back/Forward. Defaults listed but never handled before, like Ctrl+B, Ctrl+` and Ctrl+Shift+A, now work.
  - The command palette and the Keybindings view show the shortcuts in effect.
- **Fallback fonts** (#174): characters the UI and code fonts lack (symbols, CJK, emoji) are drawn from installed system fonts, found in the platform's font folders (`src/Gfx/FontFallback.cpp`); `font_fallback` in `redactor.toml` adds fonts tried first. Emoji are monochrome: SDL_ttf can't scale color (bitmap) emoji fonts.
- **Real bold and italic UI faces** (#174): IBM Plex Sans Condensed Bold and Italic are bundled (OFL, `assets/uifont-LICENSE.txt`); for another `font_ui`, the faces next to it or `font_ui_bold`/`font_ui_italic` are used, else they're synthesized as before.
- **Language servers for more languages** (#176): Python (pyright, basedpyright, pylsp), Rust (rust-analyzer), Go (gopls), Bash, CSS/HTML/JSON, TOML, PHP, Lua and Zig besides C/C++ and JS/TS, each used when installed (on PATH) (`src/LSP/LspService.cpp`).
  - `[lsp.<name>]` tables in `redactor.toml` add servers, or change or disable the built-in ones (`command`, `extensions`, `root_markers`, `language_id`, `enabled`).
  - Each file's server starts for its project folder (the nearest with `Cargo.toml`, `go.mod`, `pyproject.toml`, `.git`...), sent as the workspace root; one server per folder (part of #157).
  - The status bar shows the file's server, and "(starting)" or "(stopped)".
- **Hover as markdown** (#177): the server's docs with highlighted code blocks and the diagnostics on the line, in a popup that fits its text and scrolls when long. The Agent panel's markdown drawing is now shared (`src/Redactor/MarkdownView.cpp`).
- **Language server progress** (#181, closes #157): the status bar shows what a file's server reports doing, e.g. `clangd (indexing 45%)`. While a server starts or indexes, Go to Symbol says "No symbols yet" with that state instead of "No matching symbols", and workspace search runs the query again when indexing ends.
- **Format on save** (#182, closes #141): `format_on_save` in `[editor]` (or the Settings toggle) formats a file with its language server on Ctrl+S and `:w`, as one undo step; `[lsp.<name>] format_on_save` turns it on or off for that server's files. A server that doesn't answer within 750 ms gets the file saved as it is.
- **Language servers hear about saves** (`textDocument/didSave`), when they ask to (clangd and rust-analyzer do), with the saved text if they want it. rust-analyzer runs `cargo check` once at startup and then only on a save, so compiler errors (a borrow of a moved value, say) and clippy lints made after opening a Rust project never showed; now they do on save.
- **Uses of the symbol under the cursor are highlighted** (`textDocument/documentHighlight`), with writes (assignments, `i++`) in their own color (`editor.symbol_highlight`, `editor.symbol_highlight.write`). Asked for once the cursor rests for 250 ms; they stay while the cursor moves within one of them and go with an edit, a selection, or the cursor leaving them. Only for servers that offer it.
- **Insert Color** (Edit: Insert Color...): a color picker with a row of hues and the shades of the picked one, and its `#RRGGBB` hex, which can be typed; Enter or Insert puts the hex at the cursor (`src/Redactor/ColorPicker.hpp`).

### Fixed
- **The web build compiles and links again**: `RedactorServer`, `LlmService` and the plugin task host used things Emscripten's libraries don't have (`std::chrono::clock_cast`, ixwebsocket's HTTP types, `posix_spawnp`).
- **Remote sessions read the folder once connected**: with `--connect` the file tree could be listed before the connection was up, and then stayed empty; it is read again when the connection comes up, and terminals not yet typed into become shells on the server.
- **Tabs are kept** (#234): opening and saving a file no longer turns each tab into 8 spaces. Tabs are drawn up to the next tab stop, `tab_size` in `[editor]` columns apart (default 4, was an unused setting with default 2); Up/Down keep the column a cursor is drawn at.
- Opening a file could freeze the editor until its language server quit: when the server started while a git command ran, it inherited the pipe git's output comes through, and the editor waited for that pipe to close (#248).
- Tree-sitter is told where an edit is in byte columns, as it expects, not character columns: after non-ASCII text on a line, the edited tree's positions were off, and a removal's end was looked up on lines it had just removed (#153).
- Alt+Shift+drag box selection starts where the drag did (it used to start wherever an AI completion was last asked for) and stays rectangular over tab-indented lines (#242). Formatting a tab-indented file asks the server for tabs `tab_size` wide, not 2 (#243). The Vim block cursor on a tab covers the whole tab (#244).
- Vim mode: a count before an operator works (`2dw`, `3dd`, `2yy`, `3>>`); a put line (`ddp`, `yyp`) no longer brings an empty line, nor does `dd` on the last line or `dG` leave one; Visual mode selects through the character under the cursor, `viw` selects the word the cursor is on, and the key ending Visual mode (`d`, `c`, `y`...) no longer goes on to the next mode; `Vk` extends the selection up; each command is one undo step; macros replay the text they typed.
- An extension's new buffer (`editor::newBuffer`) opens scrolled to the top, where its cursor is.
- Ctrl+Shift+T gives the new terminal the keyboard; typing used to keep going to whatever was focused before (#164).
- A focused terminal keeps its keys: Ctrl+W, Ctrl+P, F5 and the like go to the shell; only Ctrl+Shift and Cmd shortcuts, and Ctrl+`, still run commands (#173).
- Undo, the LSP commands and accepting AI suggestions only act while the editor has the keyboard; Ctrl+Z in the agent prompt used to undo in the editor (#173).
- Keymap presets referred to commands that don't exist; they now use real ones and list only what differs from the defaults (#173).
- Keybindings view: the filter box gets typed text, buttons are labelled Change and Reset, and recorded shortcuts parse back (#173).
- Text no longer draws wider than laid out at UI scales other than 100%: fonts use light hinting, so widths scale in proportion. Code at 125% drew up to 4% wider, overrunning its box (#174).
- rust-analyzer couldn't start: the `completionItemKind` capability was sent in the wrong shape (#176).
- A file's `didOpen` went to its language server after a `didChange`, so rust-analyzer never analyzed it (#176).
- Go to definition lands on the symbol's name rather than the start of its whole declaration (#176).
- A fixed-height scrolling panel couldn't scroll through its contents (#177).
- A slow language-server answer no longer overwrites a newer one or lands in another editor: answers are matched to their requests by id, a newer request of the same kind cancels the older (`$/cancelRequest`), and an answer about a file edited since it was asked is dropped (#179, closes #147). The same goes for `lsp.*` calls to `--serve`.
- Go to Declaration, Implementation and Type Definition navigate; their answers used to be ignored (#179).
- Language servers get each file's own version number; one counter was shared by all of a server's files and restarted when any closed (#179).
- Requests a language server sends the editor (progress, configuration, workspace folders...) get answers; they were ignored, and some servers wait on them (#181).
- Format Document and Rename no longer open the completions popup, as if the edits had been typed (#182).
- Positions sent to and from language servers are counted in UTF-16, as the protocol has them, instead of in characters. On a line with accented letters, CJK or emoji before the cursor, go to definition, hover, references, rename, formatting, code actions and diagnostics landed in the wrong column; clangd sent Go to Definition to the wrong symbol (`src/LSP/LspClient.cpp`).
- Deleting text (Backspace, Delete, cutting a selection) is passed on to the language server; the server used to keep the deleted text until something resent the whole file. Typed tabs and `\r` reach the server as the buffer stores them.
- Typing in the middle of a line after a non-ASCII character keeps the cursor right after the typed text; it used to jump ahead by the extra bytes.
- Quick Fix / Code Actions (Ctrl+.) works with clangd: the request names the diagnostics on the selected lines, which clangd offers its fixes for, and asks for fixes as edits; refactorings that are commands run on the server (`workspace/executeCommand`), and the edits the server then sends (`workspace/applyEdit`) go to the open editor or the file. Actions with neither an edit nor a command, which did nothing when chosen, aren't listed. Before, clangd offered no fixes, and choosing any of its refactorings did nothing.
- A file opened under two spellings of its path (through a symlink, or with `..`) gets one tab, not two that save over each other's changes; Go to Definition answers naming the file's real path no longer open a second tab. Rename edits to an open file go to its tab rather than to the file on disk (#183, closes #156).

### Changed
- Hover is Ctrl+K Ctrl+I; Ctrl+I opened both hover and AI edit. Alt+Right accepts the next word of an AI suggestion or else goes forward, no longer both; Ctrl+Home moves the cursor to the top instead of only scrolling (#173).
- **Memory Management Refactor (Issue #112)**
  - Transitioned manual memory management (`malloc`, `realloc`, `free`) across core modules to custom RAII primitives (`RefCnt<T>`, `Box<T>`) and standard C++ containers (`std::vector`, `std::string`) to ensure deterministic cleanup and zero memory leaks.
  - **LSP / JsonRpc**: Updated `JsonRpcMsg` argument lists to utilize `RefCnt<JsonDocument>`, eliminating deep copies in the RPC pipeline and fixing AST memory leaks during `LspClient::Update()`. Serialization throughput improved significantly (~1.1M ops/sec).
  - **TextEngine / Buffer**: Modernized `Buffer` and `BufferLine` to use `std::vector` and `std::string` respectively. Safe, standard collection boundaries are strictly enforced via `std::vector::erase` and `std::string::append`, replacing destructive manual `memmove` operations. Sequentially inserting 10,000 lines now completes in ~9.8ms.
  - **ResourcePack**: Replaced raw file allocation bounds (`MAX_FILES`) with dynamically sized `std::vector<ResPackFile>`. Converted `ResourceImage` to use `Box<ResourceImage>` to automatically destruct metadata and unmap textures from VRAM.
  - **ScreenCache**: Transitioned previous frame tracking (`hashes_prev`, `hashes_curr`) to `std::vector<U64>` to resolve unmanaged `calloc` pointer usage.
- Standardized unit tests to enforce strict memory alignment rather than verifying exposed struct internal variables (`.size`).

