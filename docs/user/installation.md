# Getting Started with Redactor

Welcome to Redactor! This guide will help you build and run the editor on your machine.

## Prerequisites

Redactor is written in C++20 and uses **SDL3** for rendering. Before you begin, ensure you have the following installed:
- Git
- CMake (3.30 or newer)
- A modern C++20 compiler (GCC, Clang, or MSVC)

### Installing SDL3 Dependencies (Linux)
On Linux, you will need to install SDL3, SDL3_image, and SDL3_ttf.

For Ubuntu or Debian-based systems, you can install the required packages directly:
```bash
sudo apt-get install libsdl3-dev libsdl3-ttf-dev libsdl3-image-dev
```

If these packages are not available in your package manager, we provide a helper script to download, build, and install SDL3 automatically:
```bash
misc/get_deps.sh
```

### Windows Prerequisites
If you are on Windows, ensure that [Developer Mode](https://learn.microsoft.com/en-us/windows/apps/get-started/enable-your-device-for-development) is enabled. Redactor uses symlinks during the build process, which require Developer Mode to be active.

---

## Building from Source

1. **Clone the repository and submodules**
   Redactor relies on several submodules (like tree-sitter grammars). Make sure to fetch them when cloning:
   ```bash
   git clone https://github.com/your-username/redactor.git
   cd redactor
   git submodule update --init --recursive
   ```

2. **Generate and compile with CMake**
   Create a build directory and run CMake. By default, this will create an optimized `RelWithDebInfo` build.
   ```bash
   mkdir build
   cd build
   cmake ..
   cmake --build .
   ```

   *(Optional: Debug Build)*
   If you plan to develop Redactor or want to step through with a debugger, build in Debug mode:
   ```bash
   cmake .. -DCMAKE_BUILD_TYPE=Debug
   cmake --build .
   ```

## Running Redactor

Once built, you can launch the editor directly from the build folder:
```bash
./redactor
```

### Standalone Terminal Mode
Redactor includes a fully-featured, built-in terminal emulator. If you want to use the terminal *without* the text editor interface, you can launch it in standalone mode:
```bash
./redactor --terminal [optional_directory]
```
- **Ctrl+Shift+T:** Open a new tab
- **Ctrl+Shift+W:** Close the current tab
- **Ctrl+PageUp/PageDown:** Switch between tabs

### Standalone SQLite Mode
You can also launch Redactor directly as a standalone SQLite database explorer and query tool:
```bash
./redactor --sqlite [optional_db_file_or_directory]
```
- **Ctrl+Enter:** Execute SQL query or current selection in the query tab
- **Sidebar:** Explore tables, schema definitions, columns, and indexes
- **Export:** Export query results to CSV, JSON, or SQL INSERT statements

---

## Building for the Web (WebAssembly)

Redactor can be compiled to run entirely in the browser using Emscripten.

1. Ensure you have the [Emscripten SDK (emsdk)](https://emscripten.org/docs/getting_started/downloads.html) installed and activated in your terminal.
2. Run the following commands:
   ```bash
   mkdir build-web
   cd build-web
   emcmake cmake ..
   emmake make
   ```
3. Open the resulting HTML file in your browser:
   ```bash
   firefox redactor.html
   ```

## Next Steps

- Check out the **[Features & Usage Guide](features.md)** to learn about the command palette, AI integration, and keybindings.
- Want to write plugins? See the **[Plugin API](../plugins/umka-api.md)**.
