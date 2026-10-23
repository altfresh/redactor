#!/usr/bin/env bash
# Copies the course the editor bundles from its source repository.
#
#   scripts/sync-course.sh /path/to/umka-tut        -> courses/umka
#
# Only what the lessons need goes in: the manifest, the exercises (starters),
# the solutions and the explanations. The course's own scripts, its Lua ports
# and everything else stay in its repository.
set -euo pipefail

src="${1:?usage: sync-course.sh <course repository> [name]}"
name="${2:-umka}"
dest="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)/courses/$name"

for needed in exercises.json exercises solutions; do
  [[ -e "$src/$needed" ]] || { echo "$src has no $needed: not a course" >&2; exit 1; }
done

rm -rf "$dest"
mkdir -p "$dest/docs"
cp "$src/exercises.json" "$dest/"
cp -r "$src/exercises" "$src/solutions" "$dest/"
[[ -d "$src/docs/explanations" ]] && cp -r "$src/docs/explanations" "$dest/docs/"

commit="$(git -C "$src" rev-parse --short HEAD 2>/dev/null || echo unknown)"
echo "$commit" > "$dest.source-commit"   # beside the course, not in it: learners get a copy of the folder
echo "synced $(ls "$dest/exercises" | wc -l) exercises from $src ($commit) into $dest"
