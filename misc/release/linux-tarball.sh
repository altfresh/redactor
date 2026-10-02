#!/bin/bash
# Runs inside the misc/release/Containerfile image: builds Redactor against
# the SDL libraries in /opt/sdl and packs a self-contained tarball into /out.
# The source tree is mounted read-only at /src.
set -euo pipefail

# Build from a copy: CMake writes into the source tree (a compile_commands.json
# symlink).
SRC=/tmp/src
rm -rf "$SRC" && mkdir -p "$SRC"
tar -C /src --exclude=./.git --exclude='./build*' --exclude=./dist -cf - . | tar -C "$SRC" -xf -

NAME="redactor-linux-x86_64"
BUILD=/tmp/build
STAGE="/tmp/$NAME"

# ONNX is off: it would add ~45 MB (runtime + model) for semantic code search,
# which falls back to hash-based embeddings without it.
# Makefiles, not Ninja: in a fresh build dir Ninja treats the tree-sitter
# grammars' committed parser.c as stale and runs the tree-sitter CLI to
# regenerate it, which isn't installed (or needed).
cmake -S "$SRC" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF \
  -DCMAKE_PREFIX_PATH=/opt/sdl -DREDACTOR_ENABLE_ONNX=OFF
cmake --build "$BUILD" --target redactor -j"$(nproc)"

rm -rf "$STAGE" && mkdir -p "$STAGE/lib"
cp "$BUILD/redactor" "$STAGE/"
cp -a "$SRC"/assets "$SRC"/extensions "$SRC"/redactor.toml "$SRC"/README.md "$STAGE/"
cp -aL /opt/sdl/lib/libSDL3.so.0 /opt/sdl/lib/libSDL3_ttf.so.0 /opt/sdl/lib/libSDL3_image.so.0 "$STAGE/lib/"
patchelf --set-rpath '$ORIGIN/lib' "$STAGE/redactor"
patchelf --set-rpath '$ORIGIN' "$STAGE"/lib/*.so.0
strip --strip-unneeded "$STAGE/redactor" "$STAGE"/lib/*.so.0

# Fail here, not on a user's machine, if anything still resolves outside the
# bundle except the system libraries every desktop has.
missing=$(ldd "$STAGE/redactor" | grep "not found" || true)
[ -z "$missing" ] || { echo "unresolved libraries:"; echo "$missing"; exit 1; }

tar -C /tmp -czf "/out/$NAME.tar.gz" "$NAME"
echo "glibc required: $(objdump -T "$STAGE/redactor" "$STAGE"/lib/*.so.0 | grep -o 'GLIBC_[0-9.]*' | sort -Vu | tail -1)"
