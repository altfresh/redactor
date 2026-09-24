#pragma once

#include "TextEngine/Buffer.hpp"
#include "Basics/Types.hpp"
#include <string>
#include <vector>

// A single git conflict marker block, in the format git itself writes into
// the working tree on a conflicted merge/rebase/cherry-pick:
//
//   <<<<<<< HEAD          (start_line)
//   ours content...
//   =======               (sep_line)
//   theirs content...
//   >>>>>>> branch-name    (end_line)
//
// Only the two-way marker format is recognized; a "|||||||" common-ancestor
// line (git's diff3 conflict style) is treated as part of "ours" rather than
// parsed out, so a diff3-styled file still detects blocks correctly, just
// without a separate base section.
struct ConflictBlock
{
  I32 start_line;  // "<<<<<<< ..." line
  I32 sep_line;    // "=======" line
  I32 end_line;    // ">>>>>>> ..." line

  std::string ours_label;   // text after "<<<<<<< " (often a ref name, may be empty)
  std::string theirs_label; // text after ">>>>>>> "

  bool Contains(I32 line) const { return line >= start_line && line <= end_line; }
};

// Scans the whole buffer for conflict marker blocks. O(n) in line count;
// meant to be recomputed on every edit alongside DetectFoldRanges.
auto DetectConflictBlocks(const Buffer &buf) -> std::vector<ConflictBlock>;
