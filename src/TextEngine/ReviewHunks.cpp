#include "ReviewHunks.hpp"
#include "Diff.hpp"

#include <algorithm>

int ReviewHunk::SideAt(I32 line) const
{
  for (size_t i = 0; i < sides.size(); i++) {
    if (line >= bounds[i] && line < bounds[i + 1]) return (int)i;
  }
  return -1;
}

bool ReviewHunk::IsConflict() const
{
  for (const auto &side : sides) {
    if (side.kind == HunkSideKind::OURS || side.kind == HunkSideKind::THEIRS) return true;
  }
  return false;
}

HunkKeep ReviewHunk::KeepFor(HunkChoice choice) const
{
  HunkKeep current = KeepSide(IsConflict() ? HunkSideKind::OURS : HunkSideKind::ORIGINAL);
  HunkKeep incoming = KeepSide(IsConflict() ? HunkSideKind::THEIRS : HunkSideKind::PROPOSED);
  switch (choice) {
  case HunkChoice::CURRENT:  return current;
  case HunkChoice::INCOMING: return incoming;
  case HunkChoice::BOTH:     return current | incoming;
  }
  return 0;
}

auto HunksFromConflictBlocks(const std::vector<ConflictBlock> &blocks) -> std::vector<ReviewHunk>
{
  std::vector<ReviewHunk> hunks;
  for (const ConflictBlock &blk : blocks) {
    ReviewHunk h;
    auto add = [&](I32 begin, HunkSideKind kind) {
      h.bounds.push_back(begin);
      h.sides.push_back({kind});
    };
    add(blk.start_line, HunkSideKind::MARKER);
    add(blk.start_line + 1, HunkSideKind::OURS);
    if (blk.base_marker_line >= 0) {
      add(blk.base_marker_line, HunkSideKind::MARKER);
      add(blk.base_marker_line + 1, HunkSideKind::BASE);
    }
    add(blk.sep_line, HunkSideKind::MARKER);
    add(blk.sep_line + 1, HunkSideKind::THEIRS);
    add(blk.end_line, HunkSideKind::MARKER);
    h.bounds.push_back(blk.end_line + 1);
    hunks.push_back(std::move(h));
  }
  return hunks;
}

// Splits into lines that each keep their '\n'; only the last one may lack it.
static std::vector<std::string_view> _RvSplitLines(std::string_view s)
{
  std::vector<std::string_view> lines;
  size_t pos = 0;
  while (pos < s.size()) {
    size_t nl = s.find('\n', pos);
    size_t end = (nl == std::string_view::npos) ? s.size() : nl + 1;
    lines.push_back(s.substr(pos, end - pos));
    pos = end;
  }
  return lines;
}

// Appends lines [from, to) of `src` as one side of a hunk, every line ending in
// '\n' so the next side starts on a line of its own.
static HunkSide _RvAppendSide(ReviewLayout &out, I32 &out_line, HunkSideKind kind,
                              const std::vector<std::string_view> &src, size_t from, size_t to)
{
  HunkSide side = {kind};
  for (size_t i = from; i < to; i++) {
    out.text += src[i];
    if (!src[i].ends_with('\n')) {
      out.text += '\n';
      side.missing_final_newline = true;
    }
    out_line++;
  }
  return side;
}

static void _RvAppendHunk(ReviewLayout &out, I32 &out_line,
                          const std::vector<std::string_view> &a, size_t a_from, size_t a_to,
                          const std::vector<std::string_view> &b, size_t b_from, size_t b_to)
{
  ReviewHunk hunk;
  hunk.bounds.push_back(out_line);
  hunk.sides.push_back(_RvAppendSide(out, out_line, HunkSideKind::ORIGINAL, a, a_from, a_to));
  hunk.bounds.push_back(out_line);
  hunk.sides.push_back(_RvAppendSide(out, out_line, HunkSideKind::PROPOSED, b, b_from, b_to));
  hunk.bounds.push_back(out_line);
  out.hunks.push_back(std::move(hunk));
}

auto BuildReviewLayout(std::string_view original, std::string_view proposed) -> ReviewLayout
{
  ReviewLayout out;
  auto a = _RvSplitLines(original);
  auto b = _RvSplitLines(proposed);

  // Context wider than either file, so the diff comes back as one hunk that
  // walks every line in order and no line numbers need reconciling.
  long ctxlen = (long)(a.size() + b.size() + 1);
  DiffParsed diff = DiffCompute(original, proposed, "a", "b", ctxlen);

  size_t ai = 0, bi = 0;
  I32 out_line = 0;
  auto emit_unchanged = [&]() {
    out.text += a[ai];
    ai++;
    bi++;
    out_line++;
  };

  for (const DiffHunk &dh : diff.diff) {
    size_t hunk_start = dh.line_from_a > 0 ? (size_t)dh.line_from_a - 1 : 0;
    while (ai < hunk_start && ai < a.size() && bi < b.size()) emit_unchanged();

    size_t k = 0;
    while (k < dh.lines.size()) {
      if (dh.lines[k].kind == DiffLine::Kind::ORIGINAL) {
        if (ai >= a.size() || bi >= b.size()) break;
        emit_unchanged();
        k++;
        continue;
      }
      size_t removed = 0, added = 0;
      while (k < dh.lines.size() && dh.lines[k].kind != DiffLine::Kind::ORIGINAL) {
        if (dh.lines[k].kind == DiffLine::Kind::REMOVE) removed++;
        else added++;
        k++;
      }
      removed = std::min(removed, a.size() - ai);
      added = std::min(added, b.size() - bi);
      _RvAppendHunk(out, out_line, a, ai, ai + removed, b, bi, bi + added);
      ai += removed;
      bi += added;
    }
  }

  // Whatever the diff didn't cover is unchanged, unless the two remainders
  // disagree (a diff we couldn't follow): then show it all as one change
  // rather than guess.
  if (a.size() - ai == b.size() - bi) {
    while (ai < a.size()) emit_unchanged();
  } else {
    _RvAppendHunk(out, out_line, a, ai, a.size(), b, bi, b.size());
  }
  return out;
}

void ShiftReviewHunks(std::vector<ReviewHunk> &hunks, const TxtAction &action)
{
  if (action.type == TxtAction::Type::INSERT) {
    I32 line = action.range.from.line;
    I32 added = (I32)std::count(action.txt.begin(), action.txt.end(), '\n');
    if (added == 0) return;
    // Lines inserted at `line` stay with whichever side `line` was in.
    for (auto &h : hunks) {
      for (auto &b : h.bounds) {
        if (b > line) b += added;
      }
    }
  } else {
    BufferCurs from = action.range.from, to = action.range.to;
    if (to < from) std::swap(from, to);
    I32 removed = to.line - from.line;
    if (removed == 0) return;
    // Lines from.line+1 .. to.line merge into from.line. A boundary inside
    // that span lands on the merged line when it starts with the removed
    // range's tail (from.column == 0), else just after it.
    I32 collapsed = from.column == 0 ? from.line : from.line + 1;
    for (auto &h : hunks) {
      for (auto &b : h.bounds) {
        if (b > to.line) b -= removed;
        else if (b > from.line) b = collapsed;
      }
    }
  }

  hunks.erase(std::remove_if(hunks.begin(), hunks.end(),
                             [](const ReviewHunk &h) { return h.Start() >= h.End(); }),
              hunks.end());
}

auto ResolveReviewHunk(const Buffer &buf, const ReviewHunk &hunk, HunkKeep keep) -> HunkResolution
{
  HunkResolution res;
  res.range = buf.SanitizeRange({{hunk.Start(), 0}, {hunk.End(), 0}});

  bool strip_final_newline = false;
  for (size_t i = 0; i < hunk.sides.size(); i++) {
    if (!(keep & KeepSide(hunk.sides[i].kind))) continue;
    res.replacement += buf.GetRange(buf.SanitizeRange({{hunk.bounds[i], 0}, {hunk.bounds[i + 1], 0}}));
    strip_final_newline = hunk.sides[i].missing_final_newline;
  }

  // Only the side that was last in its file can lack the newline, and only
  // while the hunk still sits right before the buffer's (empty) last line.
  bool at_eof = !buf.lines.empty() && hunk.End() == (I32)buf.lines.size() - 1 &&
                buf.lines.back().data.empty();
  if (strip_final_newline && at_eof && res.replacement.ends_with('\n')) {
    res.replacement.pop_back();
  }
  return res;
}
