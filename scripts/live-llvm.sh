# Sourced by the other live-* scripts: finds clang 23 with its development files. Says where in $llvm.
# LIVE_LLVM: an LLVM of your own. build-live-llvm: packages unpacked with `dpkg -x`, to do without installing them.
for llvm in "$LIVE_LLVM" /usr/lib/llvm-23 "$root/build-live-llvm/usr/lib/llvm-23"; do
  [ -n "$llvm" ] && [ -x "$llvm/bin/clang++" ] && [ -f "$llvm/include/clang/AST/AST.h" ] && break
  llvm=
done
if [ -z "$llvm" ]; then
  echo "This needs clang 23 and libclang-23-dev. If your system doesn't have them, see https://apt.llvm.org:" >&2
  echo "  sudo ./llvm.sh 23 && sudo apt install libclang-23-dev" >&2
  exit 1
fi
# Packages that aren't installed don't find their own libraries.
"$llvm/bin/clang++" --version > /dev/null 2>&1 || export LD_LIBRARY_PATH="$llvm/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
# A build directory made with another clang is set up again.
for_this_clang() {
  if [ -f "$1/CMakeCache.txt" ] && ! grep -qF "$llvm/" "$1/CMakeCache.txt"; then
    rm -rf "$1/CMakeCache.txt" "$1/CMakeFiles" "$1/build.ninja"
  fi
}
