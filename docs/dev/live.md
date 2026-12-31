# Live C++: `redactor-live`

`redactor-live` runs a C++ program and keeps it in step with its source. Saving a
function gets it into the running program, state and all. What it can't swap in it
builds, restarts the program, and says why.

It is a program of its own, since it links clang. Linux on x86-64 only so far, and
experimental: see [Known limits](#known-limits).

## Trying it

It needs clang 23 with its development files. Most distributions don't have that version yet;
https://apt.llvm.org does:

```bash
wget https://apt.llvm.org/llvm.sh && sudo bash llvm.sh 23
sudo apt install libclang-23-dev ninja-build
scripts/live-demo.sh          # a small program to edit while it runs
```

The scripts also take an LLVM from elsewhere: `LIVE_LLVM=DIR`, or packages unpacked into `build-live-llvm`.
The program has to be built with clang 23 too; one built with another version is refused.

For another CMake project, configure a build directory for it:

```bash
cmake -B build-live -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=clang++-23 \
  -DCMAKE_CXX_FLAGS=-fpatchable-function-entry=5 -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build-live
redactor-live -p build-live -s . build-live/program
```

Redactor itself has a script: `scripts/live-redactor.sh [arguments...]`. Edit its source in
another editor, since a restart loses what isn't saved.

## How it works

| File | What it does |
|---|---|
| `LiveSource` | Cuts a file into declarations and says which edits are only of function bodies |
| `LiveCompare` | Says whether new code can go on with the static variables, types and lambdas of the old |
| `LiveCompiler` | Clang, kept in memory. The only file that includes clang |
| `LiveLinker` | Links the new function against the symbols of the running program |
| `LiveAgent` | A library preloaded into the program; puts patches in place |
| `LiveEngine` | Ties them together, and builds and restarts when it has to |

**What is swapped in.** The bodies of functions in `.cpp` files, and new functions there. Everything
else is built and restarted: headers (unless only comments changed), types, global variables,
`#include`s, inline functions and templates. An earlier version compared whole files to swap some of
those in too (up to b7795ff). It took thousands of lines, and minutes for some headers.

**Compiling.** For each translation unit in use, a process parses it and forks at every
source file it goes into. The copy it leaves there is a checkpoint. A save forks the
file's checkpoint, which reads the new text, skips every other function's body and
emits the edited one. Nothing is read or parsed twice, and functions, templates and
vtables the program already has aren't compiled again. (A precompiled header was tried
first: loading types back out of it took about 2 s for Redactor's agent module.)

**Swapping.** Live builds start each function with a 5-byte no-op. The agent replaces
it with a jump in one aligned write, so no thread needs to stop. A function keeps the
address it has always had, so pointers to it and vtables stay valid. A call that is
running goes on in the old code until it returns.

**State.** The new code refers to the program's own globals and static variables, which
keep their values. If a static variable or type inside a function changed, the edit is refused.

**Errors.** Code that doesn't compile changes nothing, and the program goes on. Before saying so
the engine compiles the file's text exactly as it is, in case it was taken apart wrongly.

**Debugging.** Patches are announced through the interface gdb and lldb share for
generated code, so breakpoints work in them. Start the program from the debugger with
`--wait`, which prints the environment it needs. lldb also needs
`settings set plugin.jit-loader.gdb.enable on`.

## Known limits

- **Also built and restarted:** `main`, C files, anything built with `-O1` or higher, functions that use
  `__COUNTER__`, and files with `always_inline` or `flatten` calls in them.
- **Also built and restarted:** edited functions that use a lambda or an unnamed type from outside any function, or
  from a function that has several and returns one. Clang numbers those in the order it meets them, so a patch can't tell which is which.
- **The note that an edited function is still running** (and so goes on in its old code) is a hint. It can be missing.
- **Files saved together** are swapped in one by one. If a later one needs a build, the earlier ones are in already, and it says so.
- **A first save in a file waits** until its unit has been parsed: seconds for Redactor's big ones.
  Two units are kept ready (each takes a few hundred MB).
- **Debugging:** patches have line tables only, unless `--debug-info` is given.
- Not in Redactor's own interface yet, and no macOS or Windows.

## Rules for changing it

- It works with one version of clang, whose C++ API changes with each. After moving to another, run
  the edit cases and the fuzzer, and look at how clang now writes types without a name (`Written` in
  `LiveCompiler.cpp`): that decides what counts as the same type.
- Refusing an edit costs a restart; a swap that isn't true costs the user's trust. When
  in doubt, refuse, with a reason.
- A patch must contain every function it claims (`LiveCompiler` checks).
- Checking that something was "swapped" isn't a test. Check what the program then does,
  against a clean build of the same source.

## Tests

They aren't in CTest yet. In `tests/live/`:

| File | What it does |
|---|---|
| `live_source_test.cpp` | Unit tests of `LiveSource`; built as `live_source_test` |
| `live_cases.py` | Small programs edited while they run, each checked by what it then does |
| `fuzz.py`, `fuzz_cases/` | Random programs and edits against clean clang and gcc builds, and the mistakes found that way |
| `replay.py` | Real projects' commits as live edits, then the project's own tests, against a clean build |
| `latency.py` | How long saves take on a real project |
