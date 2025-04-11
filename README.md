# Redactor

![Redactor](misc/screenshot.png)

## Table of Contents
- [Features](#features)
- [Building](#building)

Redactor is a multimedia text editor written in C using SDL3. It's intended to be fast, lightweight, extensible, cross platform.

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

## Building & Running

Use Cmake to build the project.

```bash
mkdir build
cd build
cmake ..
cmake --build .
```

```bash
./build/redactor
```

## Building for Web

```bash
mkdir build-web
cd build-web
emcmake cmake ..
emmake make
```
