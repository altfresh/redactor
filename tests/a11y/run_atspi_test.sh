#!/bin/bash
# End-to-end AT-SPI accessibility test for Redactor.
#
# Builds the standalone accessibility harness (the a11y core + the AT-SPI backend
# serving a real Buffer), brings up a headless a11y bus, and runs a scripted
# client that queries it the way Orca does — asserting role, current line, caret
# offset, word boundaries and the command-palette button all match the content.
#
# Requires: g++ (C++20), pkg-config + libdbus-1-dev, and a Python with the
# AT-SPI (gi/Atspi) bindings. On Debian/Ubuntu:
#   apt-get install -y at-spi2-core python3-gi gir1.2-atspi-2.0 xvfb dbus-x11
# Note: python3-gi's _gi is built for a specific CPython; use that interpreter
# (here python3.12). Adjust PY below if your bindings target another version.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PY="${A11Y_TEST_PYTHON:-python3.12}"
OUT="$(mktemp -d)"

echo "== building harness =="
g++ -std=c++20 -DREDACTOR_A11Y_ATSPI $(pkg-config --cflags dbus-1) -I"$ROOT/src" \
  "$ROOT/tests/a11y/harness.cpp" \
  "$ROOT/src/A11y/AtSpi.cpp" "$ROOT/src/A11y/AccText.cpp" "$ROOT/src/A11y/AccTree.cpp" \
  "$ROOT/src/TextEngine/Buffer.cpp" "$ROOT/src/Doctor/Doctor.cpp" \
  $(pkg-config --libs dbus-1) -o "$OUT/harness"

echo "== starting headless a11y bus =="
# shellcheck disable=SC1090
eval "$(bash "$ROOT/tools/a11y/atspi_env.sh" | grep '^export')"

echo "== serving tree + querying it =="
"$OUT/harness" & HPID=$!
sleep 1.5
set +e
"$PY" -I "$ROOT/tests/a11y/at_query.py"
RC=$?
set -e
kill "$HPID" 2>/dev/null || true
rm -rf "$OUT"
exit $RC
