#!/bin/sh
# Try live C++ editing: runs a small program, and every function you save in
# its world.cpp is in it before the next frame. Needs clang 23 and libclang-23-dev.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/scripts/live-llvm.sh"
build="$root/build-live"
demo="${1:-$build/demo}"

for_this_clang "$build"
for_this_clang "$demo/build"
cmake -S "$root/src/Live" -B "$build" -G Ninja -DREDACTOR_LLVM_CONFIG="$llvm/bin/llvm-config" > /dev/null
cmake --build "$build" --target redactor-live

if [ ! -d "$demo" ]; then
  mkdir -p "$demo"
  cp "$root"/tests/live/demo/* "$demo"
fi
cmake -S "$demo" -B "$demo/build" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER="$llvm/bin/clang++" \
  -DCMAKE_CXX_FLAGS=-fpatchable-function-entry=5 > /dev/null
cmake --build "$demo/build"

echo
echo "Open $demo/world.cpp in your editor, change a function and save."
echo "What the engine does goes to $demo/live.log (tail -f it in another terminal). Ctrl+C ends."
sleep 3
exec "$build/live/redactor-live" -p "$demo/build" -s "$demo" --warm "$demo/world.cpp" "$demo/build/orbit" 2> "$demo/live.log"
