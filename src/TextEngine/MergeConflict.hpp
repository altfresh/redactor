#pragma once

#include "TextEngine/Buffer.hpp"
#include "Basics/Types.hpp"
#include <string>
#include <vector>

// A single git conflict marker block, in the format git itself writes into
// the working tree on a conflicted merge/rebase/cherry-pick. Two forms:
//
//   Normal (merge.conflictStyle=merge, the default):
//     <<<<<<< HEAD          (start_line)
//     ours content...
//     =======               (sep_line)
//     theirs content...
//     >>>>>>> branch-name    (end_line)
//
//   diff3 (merge.conflictStyle=diff3, or --conflict=diff3): adds the common
//   ancestor's version of the lines between "ours" and "=======":
//     <<<<<<< HEAD                    (start_line)
//     ours content...
//     ||||||| merged common ancestors (base_marker_line)
//     base content...
//     =======                         (sep_line)
//     theirs content...
//     >>>>>>> branch-name              (end_line)
//
// base_marker_line is -1 for the normal (non-diff3) form.
struct ConflictBlock
{
  I32 start_line;              // "<<<<<<< ..." line
  I32 base_marker_line = -1;   // "||||||| ..." line, or -1 if this isn't a diff3 block
  I32 sep_line;                // "=======" line
  I32 end_line;                // ">>>>>>> ..." line

  std::string ours_label;   // text after "<<<<<<< " (often a ref name, may be empty)
  std::string theirs_label; // text after ">>>>>>> "

  bool Contains(I32 line) const { return line >= start_line && line <= end_line; }

  // Exclusive end line of the "ours" section: base_marker_line on a diff3
  // block (stopping before the "|||||||" base section), sep_line otherwise.
  I32 OursEnd() const { return base_marker_line >= 0 ? base_marker_line : sep_line; }
};

// Scans the whole buffer for conflict marker blocks. O(n) in line count;
// meant to be recomputed on every edit alongside DetectFoldRanges.
auto DetectConflictBlocks(const Buffer &buf) -> std::vector<ConflictBlock>;
