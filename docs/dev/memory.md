# Memory Management

Redactor is undergoing a refactor (Issue #112) to move away from Manual Memory Management (MMM) towards a custom RAII architecture. 

Our goal is to maintain the performance and strict allocation control of C, while enjoying the safety and ergonomics of C++20, **without** inheriting the overhead of the standard library (STL).

## Core Rules

When writing or refactoring C++ code in Redactor, strictly follow these constraints:

### 1. Avoid STL Smart Pointers
Do **NOT** use `std::shared_ptr` or `std::unique_ptr`. We avoid the standard library's memory primitives to keep our compilation times fast and maintain strict control over our allocation tracking.

### 2. Eliminate Manual Memory Management
When writing new modules or refactoring old ones, do not use raw `malloc`, `realloc`, or `free`. Use our custom RAII primitives instead.

### 3. Use Custom Primitives
We use a suite of custom RAII primitives (currently being implemented):

*   **`Box<T>`**: Use for **unique ownership** of heap-allocated objects (our equivalent to `unique_ptr`).
*   **`RefCnt<T>`**: Use for **shared ownership** (our equivalent to `shared_ptr`).
*   **`Arena`**: Use for grouped, short-lived allocations that are allocated and freed together (e.g., UI elements per frame, AST nodes).

### 4. String Handling
Do not allocate raw `char*` strings manually. Transition towards using `StrBuf` (or our custom `String` RAII primitive) for safer and more ergonomic inline string manipulation.

## Architecture Guidelines

### Trivial Copies for JSON RPC & LSP
When passing complex structures around—especially JSON RPC arguments in the Language Server Client—prioritize **trivial copy semantics**. Instead of manually deep-copying vector contents, wrap the underlying data in `RefCnt<T>`. This makes passing arguments by value fast and safe.

### Destructor Contexts
Remember that C++ destructors cannot take parameters. If cleanup requires a specific context (for example, a pointer to a specific custom allocator state), the RAII object must hold a reference to that context internally when it is created.

### Profiling
Because RAII can sometimes hide hidden costs (like atomic reference count increments or unexpected heap allocations during copying), always use profiling regions when integrating RAII into hot paths (like the rendering loop or text engine) to catch performance regressions early.