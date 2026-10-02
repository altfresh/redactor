#pragma once

#include "TextEngine/Buffer.hpp"
#include "TextEngine/TxtActionLog.hpp"
#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include <functional>
#include <string>
#include <string_view>
#include <vector>

// Review hunks: regions of a buffer where several alternative versions of
// the same lines are laid out one after another, and the user picks which
// to keep. Used for reviewing Claude's proposed edits (original vs proposed),
// and shaped so merge conflict blocks (ours / base / theirs, with the marker
// lines as their own sides) can become another source of hunks.
//
// A hunk is a contiguous partition of its lines: side i spans buffer lines
// [bounds[i], bounds[i+1]). Keeping it gapless means any line typed inside a
// hunk always belongs to some side, so resolving can never silently drop it.

enum class HunkSideKind { ORIGINAL, PROPOSED };

struct HunkSide
{
  HunkSideKind kind;
  // The side's text was the end of its file with no trailing newline. The
  // buffer layout still ends every side with '\n' (so the next side starts on
  // its own line); resolving to this side at EOF strips it back off.
  bool missing_final_newline = false;
};

struct ReviewHunk
{
  std::vector<I32> bounds; // sides.size() + 1 line boundaries, non-decreasing
  std::vector<HunkSide> sides;

  I32 Start() const { return bounds.front(); }
  I32 End() const { return bounds.back(); }
  bool Contains(I32 line) const { return line >= Start() && line < End(); }
  // Index of the side containing `line`, or -1.
  int SideAt(I32 line) const;
};

struct ReviewLayout
{
  std::string text;               // buffer contents: unchanged lines + every hunk's sides
  std::vector<ReviewHunk> hunks;  // sorted by Start()
};

// Diffs `original` against `proposed` line by line and lays out each changed
// region as an ORIGINAL side (the removed lines) followed by a PROPOSED side
// (the added lines). Identical inputs produce no hunks.
auto BuildReviewLayout(std::string_view original, std::string_view proposed) -> ReviewLayout;

// Keeps hunk line ranges in step with an edit already applied to the buffer.
// Hunks left with no lines at all are dropped.
void ShiftReviewHunks(std::vector<ReviewHunk> &hunks, const TxtAction &action);

struct HunkResolution
{
  BufferRange range;       // the whole hunk, to be removed
  std::string replacement; // inserted at range.from
};

// What resolving `hunk` to the sides of `keep` kind turns the buffer into.
auto ResolveReviewHunk(const Buffer &buf, const ReviewHunk &hunk, HunkSideKind keep) -> HunkResolution;

enum class ReviewOutcome { SAVED, REJECTED, CLOSED };

// A review in progress in an Editor: the file the result is written to, the
// remaining hunks, and who to tell once it is saved, rejected, or the tab is
// closed without a decision.
struct ReviewSession
{
  std::string target_path;
  std::string tab_name;
  std::vector<ReviewHunk> hunks;
  std::function<void(ReviewOutcome, const std::string &final_text)> on_finish;
  bool finished = false;
};

enum class ReviewAction { ACCEPT_HUNK, REJECT_HUNK, SAVE, DISCARD };

// A clickable review control as drawn this frame (window coordinates).
struct ReviewHit
{
  Rect rect;
  ReviewAction action;
  int hunk = -1;
};
