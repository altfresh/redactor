#!/bin/bash
# Builds the downloads into dist/:
#   redactor-linux-x86_64.tar.gz  self-contained Linux build (in a podman container)
#   redactor-source.zip           the source with all submodules, for other OSes
set -euo pipefail

REPO_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
DIST="$REPO_DIR/dist"
mkdir -p "$DIST"

podman build -q -t redactor-linux-builder "$REPO_DIR/misc/release" >/dev/null
podman run --rm -v "$REPO_DIR:/src:ro,Z" -v "$DIST:/out:Z" redactor-linux-builder \
  bash /src/misc/release/linux-tarball.sh

# Source: the committed tree plus every submodule's committed tree, so it
# builds without git (ixwebsocket is still fetched by CMake at configure time).
rm -f "$DIST/redactor-source.zip"
cd "$REPO_DIR"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
git archive --prefix=redactor/ HEAD | tar -x -C "$TMP"
git submodule foreach --quiet --recursive \
  'git archive --prefix="redactor/$displaypath/" HEAD | tar -x -C "'"$TMP"'"'
(cd "$TMP" && zip -qr -X "$DIST/redactor-source.zip" redactor)
ls -lh "$DIST"
