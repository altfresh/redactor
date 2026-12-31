# Redactor: Agent Rules and Guidelines

These rules apply to any automated refactors or new features being implemented in the Redactor codebase.

## Issue #112: Memory Management & RAII Refactor

When working on memory management tasks, strictly follow these constraints:

1. **Avoid Standard Smart Pointers:** Do NOT use `std::shared_ptr` or `std::unique_ptr`. We are implementing custom RAII primitives to keep strict control over allocations and avoid full STL overhead.
   - Exception: ixwebsocket's API hands out `std::shared_ptr<ix::WebSocket>` / `std::weak_ptr<ix::WebSocket>` and `std::shared_ptr<ix::ConnectionState>` (RedactorServer, ClaudeBridge). Keep them as the library gives them at that boundary; don't wrap them or spread them further.
   - Exception: clang's API takes and returns `std::unique_ptr` and `std::shared_ptr`. Use them only where it requires them, and only inside `src/Live/LiveCompiler.cpp`.
2. **Use Custom Primitives (To Be Implemented):**
   - Use `RefCnt<T>` for shared ownership.
   - Use `Box<T>` for unique ownership.
   - Use `Arena` or chunked allocators for grouped, short-lived allocations (e.g., UI elements, AST nodes).
3. **Eliminate Manual Memory Management (MMM):** When refactoring a module, replace `malloc`, `realloc`, and `free` with the custom RAII types.
4. **No Destructor Parameters:** Keep in mind that destructors cannot take parameters. If cleanup requires a context (e.g., an allocator state), the RAII object must hold a reference to it internally.
5. **Strings:** Migrate away from raw `char*` allocations. Transition towards using `StrBuf` or a custom `String` RAII primitive for safer inline string manipulation.
6. **LSP and JsonRpc:** Prioritize trivial copy semantics when passing structures, specially JSON RPC arguments, by wrapping them in `RefCnt<T>` instead of manually deep-copying vector contents.
