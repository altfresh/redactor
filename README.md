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
cmake ..
cmake --build .
```

## Testing

```bash
cmake --build build --target test_buffer
./build/Debug/test_buffer
```

## Building for Web

```bash
mkdir build-web
cd build-web
emcmake cmake ..
emmake makegit d
```

```bash
firefox redactor.html
```
