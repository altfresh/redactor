# Changelog

All notable changes to this project will be documented in this file.

## [Unreleased]

### Added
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

### Fixed
- Ctrl+Shift+T gives the new terminal the keyboard; typing used to keep going to whatever was focused before (#164).

### Changed
- **Memory Management Refactor (Issue #112)**
  - Transitioned manual memory management (`malloc`, `realloc`, `free`) across core modules to custom RAII primitives (`RefCnt<T>`, `Box<T>`) and standard C++ containers (`std::vector`, `std::string`) to ensure deterministic cleanup and zero memory leaks.
  - **LSP / JsonRpc**: Updated `JsonRpcMsg` argument lists to utilize `RefCnt<JsonDocument>`, eliminating deep copies in the RPC pipeline and fixing AST memory leaks during `LspClient::Update()`. Serialization throughput improved significantly (~1.1M ops/sec).
  - **TextEngine / Buffer**: Modernized `Buffer` and `BufferLine` to use `std::vector` and `std::string` respectively. Safe, standard collection boundaries are strictly enforced via `std::vector::erase` and `std::string::append`, replacing destructive manual `memmove` operations. Sequentially inserting 10,000 lines now completes in ~9.8ms.
  - **ResourcePack**: Replaced raw file allocation bounds (`MAX_FILES`) with dynamically sized `std::vector<ResPackFile>`. Converted `ResourceImage` to use `Box<ResourceImage>` to automatically destruct metadata and unmap textures from VRAM.
  - **ScreenCache**: Transitioned previous frame tracking (`hashes_prev`, `hashes_curr`) to `std::vector<U64>` to resolve unmanaged `calloc` pointer usage.
- Standardized unit tests to enforce strict memory alignment rather than verifying exposed struct internal variables (`.size`).

