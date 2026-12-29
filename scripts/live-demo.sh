#!/bin/sh
# Try live C++ editing: runs a small program, and every function you save in
# its world.cpp is in it before the next frame. Needs clang 18 and libclang-18-dev.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
build="$root/build-live"
demo="${1:-$build/demo}"

cmake -S "$root/src/Live" -B "$build" -G Ninja > /dev/null
cmake --build "$build" --target redactor-live

if [ ! -d "$demo" ]; then
  mkdir -p "$demo"
  cp "$root"/tests/live/demo/* "$demo"
fi
cmake -S "$demo" -B "$demo/build" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=clang++-18 \
  -DCMAKE_CXX_FLAGS=-fpatchable-function-entry=5 > /dev/null
cmake --build "$demo/build"

echo
echo "Open $demo/world.cpp in your editor, change a function and save."
echo "What the engine does goes to $demo/live.log (tail -f it in another terminal). Ctrl+C ends."
sleep 3
exec "$build/live/redactor-live" -p "$demo/build" -s "$demo" --warm "$demo/world.cpp" "$demo/build/orbit" 2> "$demo/live.log"
