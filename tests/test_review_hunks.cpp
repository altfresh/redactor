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
static std::string _ResolveAll(Buffer &buf, std::vector<ReviewHunk> hunks, HunkSideKind keep)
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
    assert(_ResolveAll(buf, layout.hunks, HunkSideKind::PROPOSED) == proposed);
  }
  {
    ReviewLayout layout = BuildReviewLayout(original, proposed);
    Buffer buf;
    buf.Insert({}, layout.text);
    assert(_ResolveAll(buf, layout.hunks, HunkSideKind::ORIGINAL) == original);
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
    HunkResolution r = ResolveReviewHunk(buf, first, HunkSideKind::PROPOSED);
    _Apply(buf, hunks, {TxtAction::Type::REMOVE, r.range, buf.GetRange(r.range)});
    _Apply(buf, hunks, {TxtAction::Type::INSERT, {r.range.from, r.range.from}, r.replacement});

    // The remaining hunk followed the edit above it
    assert(hunks.size() == 1);
    assert(buf.lines[hunks[0].Start()].data == "5");
    assert(_ResolveAll(buf, hunks, HunkSideKind::ORIGINAL) == "1\nTWO\n3\n4\n5\n");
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
    assert(_ResolveAll(buf, hunks, HunkSideKind::PROPOSED) == "a\nB\nextra\nc\n");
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
