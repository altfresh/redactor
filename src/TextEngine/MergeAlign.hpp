#pragma once

#include "TextEngine/Buffer.hpp"
#include "TextEngine/ReviewHunks.hpp"
#include "Basics/Types.hpp"
#include <string>
#include <string_view>
#include <vector>

// Line alignment between one side of a 3-pane merge view (the current or the
// incoming version, read-only) and the result in the middle (the editable
// buffer with its unresolved hunks inline).
//
// The result is first projected onto the side — each unresolved hunk
// replaced by that side's lines — and diffed against the side's text. So an
// unresolved hunk lines up with its side's lines as one chunk, and anything
// changed since (a resolved hunk, a hand edit) shows up as a changed chunk.

struct AlignChunk
{
  I32 side_from = 0, side_to = 0;     // [from, to) lines in the side pane
  I32 result_from = 0, result_to = 0; // [from, to) lines in the result
  int hunk = -1;                      // index of the unresolved hunk this chunk is, or -1
  bool equal = false;                 // identical lines on both sides

  bool IsHunk() const { return hunk >= 0; }
};

// The result with every hunk resolved to `choice` (e.g. the "ours" file for
// CURRENT). Used to build the side panes.
auto BuildSideText(const Buffer &result, const std::vector<ReviewHunk> &hunks, HunkChoice choice) -> std::string;

// Chunks covering every line of both texts, in order.
auto AlignSide(std::string_view side_text, const Buffer &result,
               const std::vector<ReviewHunk> &hunks, HunkChoice side) -> std::vector<AlignChunk>;

// Where result line `line` (fractional, e.g. the scroll position) falls on
// the side, for scrolling the panes together.
auto MapResultLineToSide(const std::vector<AlignChunk> &chunks, F32 line) -> F32;
