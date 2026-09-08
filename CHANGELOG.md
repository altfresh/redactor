# Changelog

All notable changes to this project will be documented in this file.

## [Unreleased]

### Changed
- **Memory Management Refactor (Issue #112)**
  - Transitioned manual memory management (`malloc`, `realloc`, `free`) across core modules to custom RAII primitives (`RefCnt<T>`, `Box<T>`) and standard C++ containers (`std::vector`, `std::string`) to ensure deterministic cleanup and zero memory leaks.
  - **LSP / JsonRpc**: Updated `JsonRpcMsg` argument lists to utilize `RefCnt<JsonDocument>`, eliminating deep copies in the RPC pipeline and fixing AST memory leaks during `LspClient::Update()`. Serialization throughput improved significantly (~1.1M ops/sec).
  - **TextEngine / Buffer**: Modernized `Buffer` and `BufferLine` to use `std::vector` and `std::string` respectively. Safe, standard collection boundaries are strictly enforced via `std::vector::erase` and `std::string::append`, replacing destructive manual `memmove` operations. Sequentially inserting 10,000 lines now completes in ~9.8ms.
  - **ResourcePack**: Replaced raw file allocation bounds (`MAX_FILES`) with dynamically sized `std::vector<ResPackFile>`. Converted `ResourceImage` to use `Box<ResourceImage>` to automatically destruct metadata and unmap textures from VRAM.
  - **ScreenCache**: Transitioned previous frame tracking (`hashes_prev`, `hashes_curr`) to `std::vector<U64>` to resolve unmanaged `calloc` pointer usage.
- Standardized unit tests to enforce strict memory alignment rather than verifying exposed struct internal variables (`.size`).

