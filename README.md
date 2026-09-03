# Redactor

![Redactor](misc/screenshot.png)

Redactor is text-editor written in C using SDL3. It's fast, lightweight, extensible, cross platform.

## Building & Running

Clone the submodules.
```
git submodule update --init --recursive
```

>[!WARNING]
> On Windows you'll need to enable [developer mode](https://learn.microsoft.com/en-us/windows/apps/get-started/enable-your-device-for-development), for some reason making a symlink requires this enabled. 

>[!NOTE]
> On linux, you will need to install SDL3, SDL3_image, and SDL3_ttf.
>   - On Ubuntu or Debian, run `sudo apt-get install libsdl3-dev libsd3-ttf-dev libsdl3-image-dev`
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

- 🔌 [**Umka Plugin & Declarative UI API Reference**](docs/UMKA_PLUGIN_API.md): Guide on authoring custom commands, buffer transforms, and interactive declarative UI dialogs in Umka.
- 🎨 [**Design System & UI Component Library**](design/README.md): Design tokens, SVG vector assets, and setup guide for Figma & Penpot.

