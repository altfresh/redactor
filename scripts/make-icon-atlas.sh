#!/usr/bin/env bash
# Rebuilds assets/icons2.png: the hand-drawn base atlas plus Lucide icons.
#
#   scripts/make-icon-atlas.sh
#
# The first 18 slots come unchanged from assets/icons-src/base-atlas.png; the
# Lucide SVGs in assets/icons-src/lucide/ are appended as 64x64 slots, white
# on transparent, in the order of ICONS below. Append new icons at the end so
# existing slot offsets (RedactorWindow.cpp) stay put. Needs inkscape + magick.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
src="$root/assets/icons-src"
out="$root/assets/icons2.png"

# slot 18 onwards, see the img.icons.* sub-images in RedactorWindow.cpp
ICONS=(list-tree bug bot git-pull-request map panel-left square-kanban
       circle-dot eye graduation-cap chevron-up chevron-down)

STROKE=2     # Lucide units (its default): 4px at 64px, like search/git/sqlite
VIEW=32      # viewBox side around the 24-unit grid: 4 units of padding a side

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

pad=$(awk -v v="$VIEW" 'BEGIN { print (24 - v) / 2 }')
slots=()
for name in "${ICONS[@]}"; do
  svg="$src/lucide/$name.svg"
  [[ -f "$svg" ]] || { echo "missing $svg" >&2; exit 1; }
  sed -e "s/viewBox=\"0 0 24 24\"/viewBox=\"$pad $pad $VIEW $VIEW\"/" \
      -e "s/stroke-width=\"2\"/stroke-width=\"$STROKE\"/" \
      -e 's/currentColor/#ffffff/' "$svg" > "$tmp/$name.svg"
  inkscape "$tmp/$name.svg" --export-type=png --export-width=64 --export-height=64 \
    --export-background-opacity=0 --export-filename="$tmp/$name.raw.png" 2>/dev/null
  # White RGB under every alpha, so linear filtering has no dark fringes.
  magick "$tmp/$name.raw.png" -channel RGB -evaluate set 100% +channel "$tmp/$name.png"
  slots+=("$tmp/$name.png")
done

# No timestamps, so a rebuild with the same inputs gives the same bytes.
magick "$src/base-atlas.png" "${slots[@]}" -background none +append \
  -strip -define png:exclude-chunks=date,time PNG32:"$out"
echo "wrote $out ($(magick identify -format %wx%h "$out"))"
