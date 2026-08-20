#pragma once

#include "TextEngine/Buffer.hpp"
#include "Basics/Types.hpp"
#include <vector>

// A single foldable range: folding hides lines [start_line+1, end_line].
// start_line is the "header" line (kept visible) showing the ▸/▾ toggle.
struct FoldRange
{
  I32 start_line;
  I32 end_line;

  bool Contains(I32 line) const { return line >= start_line && line <= end_line; }
  I32  Size()             const { return end_line - start_line; }
};

// Detects foldable ranges from Buffer content (brace-matching + indent-based).
// Works without tree-sitter — scans brace depth and indentation for universal
// language support, and detects markdown heading sections.
auto DetectFoldRanges(const Buffer &buf) -> std::vector<FoldRange>;
