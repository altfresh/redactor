#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/MergeAlign.hpp"
#include <cassert>
#include <string>
#include <vector>

static const char *kConflicted =
  "top\n"                 // 0
  "<<<<<<< HEAD\n"        // 1
  "ours 1\n"              // 2
  "ours 2\n"              // 3
  "=======\n"             // 4
  "theirs\n"              // 5
  ">>>>>>> feature\n"     // 6
  "bottom\n";             // 7

// Every line of both texts is covered exactly once, in order.
static void _CheckCovers(const std::vector<AlignChunk> &chunks, I32 side_lines, I32 result_lines)
{
  I32 s = 0, r = 0;
  for (const AlignChunk &c : chunks) {
    assert(c.side_from == s && c.side_to >= c.side_from);
    assert(c.result_from == r && c.result_to >= c.result_from);
    s = c.side_to;
    r = c.result_to;
  }
  assert(s == side_lines);
  assert(r == result_lines);
}

void test_merge_align()
{
  Buffer result;
  result.Insert({}, kConflicted);
  auto hunks = HunksFromConflictBlocks(DetectConflictBlocks(result));
  I32 result_lines = (I32)result.lines.size(); // includes the empty line after the last '\n'

  // 1. Side texts are the result with every conflict taken one way
  std::string ours = BuildSideText(result, hunks, HunkChoice::CURRENT);
  std::string theirs = BuildSideText(result, hunks, HunkChoice::INCOMING);
  assert(ours == "top\nours 1\nours 2\nbottom\n");
  assert(theirs == "top\ntheirs\nbottom\n");

  // 2. An unresolved conflict lines up with its side as one chunk
  {
    auto chunks = AlignSide(ours, result, hunks, HunkChoice::CURRENT);
    _CheckCovers(chunks, 4, result_lines - 1);
    assert(chunks.size() == 3);
    assert(chunks[0].equal && chunks[0].side_to == 1 && chunks[0].result_to == 1);
    assert(chunks[1].IsHunk() && chunks[1].hunk == 0);
    assert(chunks[1].side_from == 1 && chunks[1].side_to == 3);
    assert(chunks[1].result_from == 1 && chunks[1].result_to == 7);
    assert(chunks[2].equal && chunks[2].side_from == 3 && chunks[2].result_from == 7);

    auto right = AlignSide(theirs, result, hunks, HunkChoice::INCOMING);
    _CheckCovers(right, 3, result_lines - 1);
    assert(right[1].IsHunk() && right[1].side_from == 1 && right[1].side_to == 2);
  }

  // 3. After taking theirs, the ours pane shows it as a changed chunk and
  // the theirs pane as all equal
  {
    Buffer resolved;
    resolved.Insert({}, "top\ntheirs\nbottom\n");
    std::vector<ReviewHunk> none;
    auto left = AlignSide(ours, resolved, none, HunkChoice::CURRENT);
    _CheckCovers(left, 4, 3);
    assert(left.size() == 3);
    assert(!left[1].equal && !left[1].IsHunk());
    assert(left[1].side_from == 1 && left[1].side_to == 3);
    assert(left[1].result_from == 1 && left[1].result_to == 2);

    auto right = AlignSide(theirs, resolved, none, HunkChoice::INCOMING);
    assert(right.size() == 1 && right[0].equal);
  }

  // 4. A side that keeps no lines still gets a (side-empty) chunk for the hunk
  {
    Buffer empty_ours;
    empty_ours.Insert({}, "a\n<<<<<<< HEAD\n=======\nnew\n>>>>>>> x\nb\n");
    auto h = HunksFromConflictBlocks(DetectConflictBlocks(empty_ours));
    std::string side = BuildSideText(empty_ours, h, HunkChoice::CURRENT);
    assert(side == "a\nb\n");
    auto chunks = AlignSide(side, empty_ours, h, HunkChoice::CURRENT);
    _CheckCovers(chunks, 2, (I32)empty_ours.lines.size() - 1);
    bool found = false;
    for (auto &c : chunks) {
      if (c.IsHunk()) {
        found = true;
        assert(c.side_from == c.side_to && c.side_from == 1);
        assert(c.result_from == 1 && c.result_to == 5);
      }
    }
    assert(found);
  }

  // 5. Scrolling: equal lines map 1:1, a hunk maps proportionally
  {
    auto chunks = AlignSide(ours, result, hunks, HunkChoice::CURRENT);
    assert(MapResultLineToSide(chunks, 0.0f) == 0.0f);
    assert(MapResultLineToSide(chunks, 1.0f) == 1.0f);             // hunk start
    assert(MapResultLineToSide(chunks, 4.0f) == 2.0f);             // halfway through 6 lines -> 1 of 2
    assert(MapResultLineToSide(chunks, 7.0f) == 3.0f);             // "bottom"
    assert(MapResultLineToSide(chunks, 9.0f) == 5.0f);             // past the end keeps going
  }

  // 6. A Claude review: original | result | proposal
  {
    ReviewLayout layout = BuildReviewLayout("a\nb\nc\n", "a\nB\nc\n");
    Buffer review;
    review.Insert({}, layout.text);
    std::string original = BuildSideText(review, layout.hunks, HunkChoice::CURRENT);
    std::string proposal = BuildSideText(review, layout.hunks, HunkChoice::INCOMING);
    assert(original == "a\nb\nc\n" && proposal == "a\nB\nc\n");
    auto chunks = AlignSide(proposal, review, layout.hunks, HunkChoice::INCOMING);
    _CheckCovers(chunks, 3, (I32)review.lines.size() - 1);
    assert(chunks[1].IsHunk() && chunks[1].result_from == 1 && chunks[1].result_to == 3);
  }
}
REGISTER_TEST(test_merge_align);
