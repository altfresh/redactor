# Redactor for Android

This directory contains the Android application wrapper for Redactor using **SDL3 Native Activity** and the Android NDK.

## Architecture

```
┌─────────────────────────────────────────────────────────────┐
│               Android Application (APK)                     │
│  - RedactorActivity (subclasses org.libsdl.app.SDLActivity)  │
│  - libSDL3.so, libSDL3_ttf.so, libSDL3_image.so             │
│  - libredactor.so (C++20, SDL3 renderer & UI engine)        │
│  - Assets packaged in APK (assets/, extensions/, toml)      │
└──────────────────────────────┬──────────────────────────────┘
                               │
                               │ WebSocket JSON-RPC 2.0 (RemoteClient)
                               ▼
┌─────────────────────────────────────────────────────────────┐
│           Remote Machine: `redactor --serve`                │
│  - Serves workspace files (`fs.*`)                          │
│  - Runs Language Servers (clangd, rust-analyzer, etc.)      │
│  - Runs Git commands (`git.*`)                              │
│  - PTY shells (`term.*`) streaming back via WS push         │
└─────────────────────────────────────────────────────────────┘
```

### Why Native (SDL3 NDK) over WebAssembly?
1. **Virtual Keyboard & IME**: Android's soft keyboard works out of the box via `SDL_StartTextInput()` and `SDL_SetTextInputArea()`. On WebAssembly/browser canvas, mobile virtual keyboard input is notoriously broken or requires hidden DOM textarea workarounds.
2. **Performance**: Direct hardware-accelerated rendering (OpenGL ES / Vulkan) supporting 90Hz/120Hz refresh rates with significantly lower battery draw than running inside a mobile browser/WebView.
3. **Background Persistence**: Native Android handles socket connections and app lifecycle (`SDL_EVENT_WILL_ENTER_BACKGROUND` / `DID_ENTER_BACKGROUND`) without the browser aggressively killing the tab.

## Prerequisites

- **Android SDK & NDK**: NDK r26 or newer (minimum API 24, target API 34).
- **CMake**: 3.30+
- **Gradle**: 8.4+

## Building with Android Studio or CLI

### Command Line
```bash
cd android
./gradlew assembleDebug
```
The resulting APK will be at:
`android/app/build/outputs/apk/debug/app-debug.apk`

### Installing on Device / Emulator
```bash
adb install -r android/app/build/outputs/apk/debug/app-debug.apk
```

## Remote File Editing Workflow

1. On your development machine or VPS, start the Redactor daemon:
   ```bash
   redactor --serve /path/to/my/project
   ```
   Note the printed port and token (or find them in `~/.redactor/server/<port>.lock`).

2. In the Android app, connect to the remote workspace via `RemoteClient`:
   - Host: `<your-ip-or-tailscale-name>`
   - Port: `<port>`
   - Token: `<token>`

3. The Android app now edits remote files, runs remote language servers, and executes terminal commands remotely while rendering locally at native speed.
