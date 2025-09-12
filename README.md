# Redactor

![Redactor](misc/screenshot.png)

## Table of Contents
- [Vision](#vision)
- [Timeline](#timeline)
- [Features](#features)
- [Building](#building)

## [Features]

Redactor is a multimedia text editor written in C using SDL3. It's intended to be fast, lightweight, extensible, cross platform.

## Vision
- Redactor AI: implement AI features @Matoo125
- Redactor Text: basic text editing @Matoo125
- Redactor IDE: C++ support @ske2004

**Maybe later**:
- Redactor DB: admin for csv, sqlite, and more...
- Redactor Web: WebAssembly SDK for JS
- Redactor Cloud: on demand IDE

## Timeline
1) release demo for IDE | Q4 2025
2) grow the dev team | Q1-Q2 2026
3) gather investment | Q3-Q4 2026

## Features

- **Text Editing**
  - Basic text input and editing
  - Line wrapping and handling
  - UTF-8 support
  - Tab support

- **Navigation**
  - Arrow key navigation
  - Word-by-word navigation (Ctrl + Arrow keys)
  - Line number display (toggle with Ctrl + L)
  - Goto line functionality (Ctrl + G)

- **Selection & Clipboard**
  - Text selection with mouse
  - Copy (Ctrl + C)
  - Cut (Ctrl + X)
  - Paste (Ctrl + V)
  - Select all (Ctrl + A)

- **Undo/Redo**
  - Undo functionality (Ctrl + Z)

- **UI Features**
  - Scrollable view
  - Cursor highlighting
  - Text selection highlighting
  - Line number display

- **Web Support**
  - Currently it simply works pretty much the same as the native version. I'm planning to make the web version to be a minimal version of the editor that you can use for code block embeds, basic editing, e.t.c. The core idea is that it will have a button to open the editor in the desktop version.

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
cmake ..
cmake --build .
```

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
