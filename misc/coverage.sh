#!/usr/bin/env bash
# Line/branch coverage of src/ by unit_tests.
#
#   misc/coverage.sh [build-dir]       (default: build-coverage)
#
# Builds unit_tests with REDACTOR_COVERAGE=ON, runs it from the source root,
# then prints a summary and the files with the most uncovered lines, and
# writes an HTML report to <build-dir>/coverage/index.html. Needs gcovr, or
# uvx to fetch it. unit_tests builds every source but the entry point
# (src/Boot), so the totals are of the whole app.
set -euo pipefail

cd "$(dirname "$0")/.."
build="${1:-build-coverage}"

if command -v gcovr > /dev/null; then
  gcovr=(gcovr)
elif command -v uvx > /dev/null; then
  gcovr=(uvx gcovr)
else
  echo "coverage.sh: needs gcovr (pip install gcovr) or uvx" >&2
  exit 1
fi

cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Debug -DREDACTOR_COVERAGE=ON > /dev/null
cmake --build "$build" --target unit_tests
find "$build" -name '*.gcda' -delete
# Objects the build no longer makes (a source moved into a unity file) leave
# their coverage notes behind, which gcovr would read and mismatch.
ninja -C "$build" -t cleandead > /dev/null
find "$build" -name '*.gcno' | while read -r notes; do
  [ -e "${notes%.gcno}.o" ] || rm -f "$notes"
done

# A failing test still leaves its coverage behind; report it either way.
status=0
"$build/unit_tests" -j || status=$?

mkdir -p "$build/coverage"
"${gcovr[@]}" --root . --filter 'src/' "$build" --gcov-ignore-errors=all \
  --print-summary --txt "$build/coverage/files.txt" \
  --html-details "$build/coverage/index.html" | tail -3

echo
echo "Most uncovered lines:"
grep -E '^src/' "$build/coverage/files.txt" |
  awk '{ printf "%6d of %5d  %5s  %s\n", $2 - $3, $2, $4, $1 }' |
  sort -rn | head -15 || true  # head closing the pipe early isn't a failure
echo
echo "HTML report: $build/coverage/index.html"
exit $status
