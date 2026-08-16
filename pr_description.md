# Hardening Custom Buffers, Fixing Memory Safety Issues, and Adding Unit Tests

## Summary
This PR addresses several critical code quality issues, memory safety vulnerabilities, and robustness defects identified in the custom components of the **Redactor** text editor. It also configures CMake to support sanitizers and adds a suite of automated unit tests.

---

## Key Changes

### 1. Memory Safety & Hardened Runtime Bounds Checking
* **Safe String Buffering**: Refactored boundary checks in StrBuf::AddStr and StrBuf::AddFormatV to throw std::runtime_error instead of using debug-only assertions, preventing heap overflow vulnerabilities in release builds.
* **Temporary String Buffers**: Replaced assertions in TempStringBuf with std::runtime_error throws to safeguard stack copies.
* **UI Elements Allocation**: Replaced element-limit assertions in AllocElement with runtime checks to prevent out-of-bounds writes into the element array.

### 2. Bug Fixes
* **Off-by-One Heap Corruption**: Corrected the string null-termination logic in StrBuf::AddStr and StrBuf::AddFormatV which previously wrote the null terminator outside the allocated bounds.
* **va_list Consumption Bug**: Fixed an argument corruption issue in StrBuf::AddFormatV where va_list arguments were being consumed before va_copy was performed.
* **std::string_view Slicing Lifetime**: Fixed the unsafe parsing of non-null-terminated string views in Config::ParseHex by copying input to a local stack buffer before calling strtoul.
* **Static Refactoring**: Moved ParseHex from file-scope static to a static method of the Config class to allow clean external unit testing.
* **Unity Build Headers**: Fixed missing dependencies (<cstdlib>, <vector>, <string>, <cstring>) in ScratchArena.cpp, FS.hpp, and TempStringBuf.hpp.

### 3. Stability & Robustness Improvements
* **Robust File Loading**: Modified the Editor constructor to gracefully create a new empty buffer when a file does not exist on disk, rather than aborting the editor process with Doctor::Fatal and losing unsaved work.

### 4. Testing & Diagnostics
* **Sanitizers**: Added USE_ASAN and USE_TSAN compilation options to CMakeLists.txt for AddressSanitizer and ThreadSanitizer checks.
* **Automated Unit Tests**: Created tests/unit_tests.cpp to verify StrBuf, TempStringBuf bounds, and Config::ParseHex safety checks.

---

## How to Test
Compile and run the test suite with AddressSanitizer enabled:
```bash
mkdir -p build-native && cd build-native
cmake -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DUSE_ASAN=ON ..
make -j$(nproc) unit_tests
./unit_tests
```
