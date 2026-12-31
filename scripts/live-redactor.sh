#!/bin/sh
# Runs Redactor with live C++ editing: open its source in another editor, change a function
# and save, and the running Redactor has it. Any other change is built, and Redactor started
# again: what isn't saved in it is lost. Needs clang 23 and libclang-23-dev.
# usage: scripts/live-redactor.sh [redactor arguments...]
#   LIVE_JOBS  how many files to compile at once (default: as many as there's memory for, at 1.5 GB each)
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/scripts/live-llvm.sh"
engine="$root/build-live"
build="$root/build-live-redactor"
# Asked again before each build.
jobs="\$(awk -v cores=\$(nproc) '/^MemAvailable/ { n = int(\$2 / 1500000); if (n > cores) n = cores; if (n < 1) n = 1; print n }' /proc/meminfo)"
jobs="${LIVE_JOBS:-$jobs}"
build_it="cmake --build '$build' --target redactor -j $jobs"

for_this_clang "$engine"
for_this_clang "$build"
[ -f "$engine/build.ninja" ] || cmake -S "$root/src/Live" -B "$engine" -G Ninja -DREDACTOR_LLVM_CONFIG="$llvm/bin/llvm-config" > /dev/null
cmake --build "$engine" --target redactor-live -j 1
[ -f "$build/build.ninja" ] || cmake -S "$root" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_COMPILER="$llvm/bin/clang" -DCMAKE_CXX_COMPILER="$llvm/bin/clang++" \
  -DCMAKE_CXX_FLAGS=-fpatchable-function-entry=5 -DCMAKE_CXX_SCAN_FOR_MODULES=OFF \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DSDL_OPENGLES=OFF
sh -c "$build_it"

# The file worked on last is read ahead, so its first save doesn't wait for that.
last=$(find "$root/src" -name '*.cpp' ! -name '_amalgam*' ! -path '*/Live/*' -printf '%T@ %p\n' | sort -rn | head -1 | cut -d' ' -f2-)

echo
echo "Edit a function under $root/src in another editor and save it."
echo "What happens to each save is said here:"
exec "$engine/live/redactor-live" -p "$build" -s "$root" --cwd "$PWD" --warm "$last" \
  --build "$build_it" "$build/redactor" "$@"
