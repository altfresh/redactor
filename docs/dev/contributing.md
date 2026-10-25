# Redactor: Contribution Guidelines

## Style guide

1. Use the following naming convention:

```
FunctionName
TypeName
var_name
ENUM_MEMBER_NAME
CONST_NAME
STATIC_VAR_NAME
ModuleName
```

2. Use common shorthands for names:

```
Buf <> Buf
Cfg <> Config
Chk <> Check
Msg <> Message
Que <> Queue
Str <> String
Vec <> Vector
```

3. Put braces for structs, enums, unions and functions on a new line, except for lambdas. Otherwise put braces on the same line.

```
auto Function() -> void
{
  if (a) {

  } else {

  }
}

struct Type
{

}
```

4. Use 2 spaces for indentation.

5. Use `auto ...() -> T` type, it aligns the names nicely and allows to use `decltype` on parameters (well, this is rare, but it's better to be consistent).

6. **Methods vs Procedures**:
   - **Methods (`obj.DoSomething()`)**: Use methods when a function directly mutates or heavily relies on the internal, private state of a specific struct/class instance.
   - **Procedures (`Module::DoSomething(obj)`)**: Prefer standalone procedures (often within namespaces or as static methods) for stateless utility functions, pure functions, or algorithms that operate on data without needing access to private implementation details. This keeps types small and separates logic from data.

## Structure guide

In general there's 2 choices when making a C++ projects: compiling each module individually or using Unity/Jumbo builds. I first tried to go full unity-build, but this proven to be pretty slow once the main TU got too large. For this reason each sub-module of the project has it's own TU `<Submodule>_All.cpp` that includes all the C++ files. This approach also means that you don't need to re-run CMake to add a file in a submodule, saves a lot of compile time.

Right now the assumption is the final project should also be compilable with a single TU to give compiler more info, but this isn't that necessary.

Put changelogs into `doc/Changelog.MD`, but this might be temporary.

## Memory safety & Memory guidelines

The project strictly follows RAII principles. Standard memory allocations must use custom RAII primitives (`RefCnt<T>` for shared objects and `Box<T>` for unique ownership) to guarantee zero memory leaks and deterministic destruction without relying on manual `malloc`/`free` boundaries. Short-lived allocations (e.g., UI and AST nodes) should utilize `std::vector` or localized Arena chunk allocators.

## Guidelines

- Prefer to not have management procedures: Unless re-creating the object will take a big performance hit, it's almost always better to create a new instance instead, avoids a lot of errors with mutability.

## Handling tasks

Assign GitHub issues before solving them, if it doesn't exist, create it, and assign to yourself. You can use `todo.txt` as a local scratchpad to track local progress, this file is in gitignore by default. 
## Tests

`build/unit_tests` runs everything offline (`--test=<substring>` filters, `--list` lists, `-j` runs one test per core). The ACP checks use a fake agent. Run it from the repository root; tests that read `extensions/` skip otherwise.

On Linux and macOS each test runs in its own forked process with its own `TMPDIR`, `HOME` and XDG dirs (and a `.gitconfig` with a test identity), so a failed `assert()`, a crash, a leak report or a hang (`--timeout=<s>`, default 120) fails that one test, and the run carries on. Only a failing test's output is shown (`-v` shows all), and its files are kept for a look. Get a fresh directory with `TestTempDir("name")`, and end a test that can't run here with `TestSkip("why")`, which is reported as a skip, not a pass. `--no-fork` runs everything in one process, for a debugger. `tests/test_git_repo.hpp` sets up throwaway git repositories.

`unit_tests` builds the same sources as the app (`REDACTOR_CORE_SOURCES` in CMakeLists.txt, everything but `src/Boot`), so a test can drive the real thing: `tests/test_app.hpp`'s `TestApp` starts a `RedactorApp` on a scratch workspace with its window on SDL's dummy video driver (no display needed), and feeds it keys, text, clicks and commands through the same `HandleEvent` and `Iterate` as the main loop. See `tests/test_app_window.cpp`. Prefer that over re-implementing app logic in a test.

`misc/coverage.sh` builds an instrumented `unit_tests`, runs it and prints line and branch coverage of `src/`, plus the files with the most untested lines (HTML report in `build-coverage/coverage/`).

`tests/real_agent.sh [build-dir]` is an opt-in contract test against the real Claude Code ACP adapter (`tests/test_real_agent.cpp`): initialize, session/new, a file-creating prompt, cancel, session/load. It needs network and a `claude` login and costs a few cents on Haiku. It is skipped unless `REDACTOR_REAL_AGENT=1`, which the script sets, along with a scratch npm cache under `<build-dir>/real-agent/` (never `~/.npm`). Run it before bumping the pinned adapter version (`Config::DEFAULT_CLAUDE_ACP_PACKAGE`); `REDACTOR_AGENT_PACKAGE=<pkg>@<version>` tries a candidate without changing the pin.
