#include "test_common.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/ReviewHunks.hpp"
#include <cassert>
#include <string>
#include <vector>

// Applies an edit the way Editor does (buffer first, then hunk bookkeeping).
static void _Apply(Buffer &buf, std::vector<ReviewHunk> &hunks, TxtAction action)
{
  if (action.type == TxtAction::Type::INSERT) {
    buf.Insert(action.range.from, action.txt);
  } else {
    buf.Remove(action.range);
  }
  ShiftReviewHunks(hunks, action);
}

// Resolves every hunk, last first, keeping `keep`; returns the final text.
static std::string _ResolveAll(Buffer &buf, std::vector<ReviewHunk> hunks, HunkKeep keep)
{
  while (!hunks.empty()) {
    ReviewHunk h = hunks.back();
    hunks.pop_back();
    HunkResolution r = ResolveReviewHunk(buf, h, keep);
    _Apply(buf, hunks, {TxtAction::Type::REMOVE, r.range, buf.GetRange(r.range)});
    if (!r.replacement.empty()) {
      _Apply(buf, hunks, {TxtAction::Type::INSERT, {r.range.from, r.range.from}, r.replacement});
    }
  }
  return buf.GetRange(buf.GetWholeRange());
}

static void _CheckRoundTrip(const std::string &original, const std::string &proposed)
{
  {
    ReviewLayout layout = BuildReviewLayout(original, proposed);
    Buffer buf;
    buf.Insert({}, layout.text);
    assert(_ResolveAll(buf, layout.hunks, KeepSide(HunkSideKind::PROPOSED)) == proposed);
  }
  {
    ReviewLayout layout = BuildReviewLayout(original, proposed);
    Buffer buf;
    buf.Insert({}, layout.text);
    assert(_ResolveAll(buf, layout.hunks, KeepSide(HunkSideKind::ORIGINAL)) == original);
  }
}

void test_review_hunks()
{
  // 1. Layout: a modified line becomes ORIGINAL then PROPOSED lines
  {
    ReviewLayout layout = BuildReviewLayout("a\nb\nc\n", "a\nB\nc\n");
    assert(layout.text == "a\nb\nB\nc\n");
    assert(layout.hunks.size() == 1);
    const ReviewHunk &h = layout.hunks[0];
    assert(h.bounds == std::vector<I32>({1, 2, 3}));
    assert(h.sides[0].kind == HunkSideKind::ORIGINAL);
    assert(h.sides[1].kind == HunkSideKind::PROPOSED);
    assert(h.SideAt(1) == 0 && h.SideAt(2) == 1 && h.SideAt(3) == -1);
  }

  // 2. Identical inputs: no hunks, text unchanged
  {
    ReviewLayout layout = BuildReviewLayout("x\ny\n", "x\ny\n");
    assert(layout.hunks.empty());
    assert(layout.text == "x\ny\n");
  }

  // 3. Accepting everything gives the proposal, rejecting gives the original —
  // for edits, pure insertions/deletions, several hunks, empty files, and a
  // missing final newline on either side.
  _CheckRoundTrip("a\nb\nc\n", "a\nB\nc\n");
  _CheckRoundTrip("a\nc\n", "a\nb1\nb2\nc\n");
  _CheckRoundTrip("a\nb\nc\nd\n", "a\nd\n");
  _CheckRoundTrip("1\n2\n3\n4\n5\n6\n7\n8\n", "1\nTWO\n3\n4\n5\n6\nSEVEN\n8\nNINE\n");
  _CheckRoundTrip("", "new file\n");
  _CheckRoundTrip("old\n", "");
  _CheckRoundTrip("foo", "foo\nbar\n");
  _CheckRoundTrip("foo\nbar\n", "foo\nbaz");
  _CheckRoundTrip("x", "y");

  // 4. Per-hunk choices: accept the first change, reject the second
  {
    ReviewLayout layout = BuildReviewLayout("1\n2\n3\n4\n5\n", "1\nTWO\n3\n4\nFIVE\n");
    assert(layout.hunks.size() == 2);
    Buffer buf;
    buf.Insert({}, layout.text);
    std::vector<ReviewHunk> hunks = layout.hunks;

    ReviewHunk first = hunks[0];
    hunks.erase(hunks.begin());
    HunkResolution r = ResolveReviewHunk(buf, first, KeepSide(HunkSideKind::PROPOSED));
    _Apply(buf, hunks, {TxtAction::Type::REMOVE, r.range, buf.GetRange(r.range)});
    _Apply(buf, hunks, {TxtAction::Type::INSERT, {r.range.from, r.range.from}, r.replacement});

    // The remaining hunk followed the edit above it
    assert(hunks.size() == 1);
    assert(buf.lines[hunks[0].Start()].data == "5");
    assert(_ResolveAll(buf, hunks, KeepSide(HunkSideKind::ORIGINAL)) == "1\nTWO\n3\n4\n5\n");
  }

  // 5. Typing inside a hunk: new lines join the side they were typed in and
  // survive resolving to that side
  {
    ReviewLayout layout = BuildReviewLayout("a\nb\nc\n", "a\nB\nc\n");
    Buffer buf;
    buf.Insert({}, layout.text);   // a / b / B / c
    std::vector<ReviewHunk> hunks = layout.hunks;
    _Apply(buf, hunks, {TxtAction::Type::INSERT, {{2, 1}, {2, 1}}, "\nextra"});
    assert(hunks[0].bounds == std::vector<I32>({1, 2, 4}));
    assert(_ResolveAll(buf, hunks, KeepSide(HunkSideKind::PROPOSED)) == "a\nB\nextra\nc\n");
  }

  // 6. Enter at column 0 of the first proposed line adds a proposed line
  {
    ReviewLayout layout = BuildReviewLayout("a\nb\nc\n", "a\nB\nc\n");
    Buffer buf;
    buf.Insert({}, layout.text);
    std::vector<ReviewHunk> hunks = layout.hunks;
    _Apply(buf, hunks, {TxtAction::Type::INSERT, {{2, 0}, {2, 0}}, "\n"});
    assert(hunks[0].bounds == std::vector<I32>({1, 2, 4}));
  }

  // 7. Edits outside a hunk shift it; deleting a hunk's lines drops it
  {
    ReviewLayout layout = BuildReviewLayout("a\nb\nc\n", "a\nB\nc\n");
    Buffer buf;
    buf.Insert({}, layout.text);
    std::vector<ReviewHunk> hunks = layout.hunks;
    _Apply(buf, hunks, {TxtAction::Type::INSERT, {{0, 0}, {0, 0}}, "top\n"});
    assert(hunks[0].bounds == std::vector<I32>({2, 3, 4}));
    _Apply(buf, hunks, {TxtAction::Type::REMOVE, {{0, 0}, {1, 0}}, "top\n"});
    assert(hunks[0].bounds == std::vector<I32>({1, 2, 3}));
    _Apply(buf, hunks, {TxtAction::Type::REMOVE, {{1, 0}, {3, 0}}, "b\nB\n"});
    assert(hunks.empty());
  }
}
REGISTER_TEST(test_review_hunks);

// Resolves the one conflict in `text` with `choice`, the way Editor does.
static std::string _ResolveConflict(const std::string &text, HunkChoice choice)
{
  Buffer buf;
  buf.Insert({}, text);
  auto hunks = HunksFromConflictBlocks(DetectConflictBlocks(buf));
  assert(hunks.size() == 1);
  HunkResolution r = ResolveReviewHunk(buf, hunks[0], hunks[0].KeepFor(choice));
  buf.Remove(r.range);
  buf.Insert(r.range.from, r.replacement);
  return buf.GetRange(buf.GetWholeRange());
}

void test_conflict_hunks()
{
  // 1. A two-way block becomes marker / ours / marker / theirs / marker
  {
    Buffer buf;
    buf.Insert({}, "top\n<<<<<<< HEAD\nours\n=======\ntheirs\n>>>>>>> feature\nbottom\n");
    auto hunks = HunksFromConflictBlocks(DetectConflictBlocks(buf));
    assert(hunks.size() == 1);
    const ReviewHunk &h = hunks[0];
    assert(h.bounds == std::vector<I32>({1, 2, 3, 4, 5, 6}));
    assert(h.sides.size() == 5);
    assert(h.sides[0].kind == HunkSideKind::MARKER);
    assert(h.sides[1].kind == HunkSideKind::OURS);
    assert(h.sides[2].kind == HunkSideKind::MARKER);
    assert(h.sides[3].kind == HunkSideKind::THEIRS);
    assert(h.sides[4].kind == HunkSideKind::MARKER);
    assert(h.IsConflict());
    assert(h.Contains(1) && h.Contains(5) && !h.Contains(6));
  }

  // 2. Same results as the old marker-based resolver: markers go, the chosen
  // side(s) stay, in order
  std::string two_way = "top\n<<<<<<< HEAD\nours\n=======\ntheirs\n>>>>>>> feature\nbottom\n";
  assert(_ResolveConflict(two_way, HunkChoice::CURRENT) == "top\nours\nbottom\n");
  assert(_ResolveConflict(two_way, HunkChoice::INCOMING) == "top\ntheirs\nbottom\n");
  assert(_ResolveConflict(two_way, HunkChoice::BOTH) == "top\nours\ntheirs\nbottom\n");

  // 3. diff3: the base section is its own side and never kept by a choice
  {
    std::string diff3 = "<<<<<<< HEAD\nours\n||||||| base\nbase\n=======\ntheirs\n>>>>>>> feature\n";
    Buffer buf;
    buf.Insert({}, diff3);
    auto hunks = HunksFromConflictBlocks(DetectConflictBlocks(buf));
    assert(hunks.size() == 1);
    assert(hunks[0].sides.size() == 7);
    assert(hunks[0].sides[3].kind == HunkSideKind::BASE);
    assert(_ResolveConflict(diff3, HunkChoice::CURRENT) == "ours\n");
    assert(_ResolveConflict(diff3, HunkChoice::INCOMING) == "theirs\n");
    assert(_ResolveConflict(diff3, HunkChoice::BOTH) == "ours\ntheirs\n");
  }

  // 4. Empty sides resolve to nothing
  assert(_ResolveConflict("<<<<<<< HEAD\n=======\ntheirs\n>>>>>>> x\n", HunkChoice::CURRENT) == "");

  // 5. For a proposed edit, current = original and incoming = proposal
  {
    ReviewLayout layout = BuildReviewLayout("a\n", "b\n");
    const ReviewHunk &h = layout.hunks[0];
    assert(!h.IsConflict());
    assert(h.KeepFor(HunkChoice::CURRENT) == KeepSide(HunkSideKind::ORIGINAL));
    assert(h.KeepFor(HunkChoice::INCOMING) == KeepSide(HunkSideKind::PROPOSED));
    assert(h.KeepFor(HunkChoice::BOTH) == (KeepSide(HunkSideKind::ORIGINAL) | KeepSide(HunkSideKind::PROPOSED)));
  }
}
REGISTER_TEST(test_conflict_hunks);
