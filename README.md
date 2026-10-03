# Redactor

![Redactor](misc/screenshot.png)

Redactor is a blazingly fast, lightweight text editor written in C++20 using SDL3. It features a custom immediate-mode UI, custom RAII memory primitives, embedded Umka scripting, and a built-in terminal. It is designed to be highly extensible, cross-platform, and an excellent codebase for learning systems programming and editor architecture.

## Building & Running

Clone the submodules.
```
git submodule update --init --recursive
```

>[!WARNING]
> On Windows you'll need to enable [developer mode](https://learn.microsoft.com/en-us/windows/apps/get-started/enable-your-device-for-development), for some reason making a symlink requires this enabled. 

>[!NOTE]
> On linux, you will need to install SDL3, SDL3_image, and SDL3_ttf.
>   - On Ubuntu or Debian, run `sudo apt-get install libsdl3-dev libsdl3-ttf-dev libsdl3-image-dev`
>   - If that didn't work, run `misc/get_deps.sh`, this will build and install SDL3 on your system. 

Use Cmake to build the project.

```bash
mkdir build
cd build
cmake ..            # defaults to an optimized RelWithDebInfo build
cmake --build .
```

For a debug build (no optimizations, useful when stepping in a debugger), pass
`-DCMAKE_BUILD_TYPE=Debug` to the `cmake ..` step.

To use Redactor's terminal on its own, without the editor, run
`./redactor --terminal [dir]`. Ctrl+Shift+T opens a tab, Ctrl+Shift+W closes
one, Ctrl+PageUp/PageDown switch between them, and every other key goes to the
shell. The window closes when its last shell exits.

## Building for Web

```bash
mkdir build-web
cd build-web
emcmake cmake ..
emmake make
```

```bash
firefox redactor.html
```

## Documentation

- 🔌 [**Umka Plugin API Reference**](docs/UMKA_PLUGIN_API.md): Guide on authoring custom commands in Umka, a real embedded scripting language.
- 🎨 [**Design System & UI Component Library**](design/README.md): Design tokens, SVG vector assets, and setup guide for Figma & Penpot.

