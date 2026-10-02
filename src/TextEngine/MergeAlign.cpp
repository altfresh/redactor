#include "MergeAlign.hpp"
#include "Diff.hpp"

#include <algorithm>

auto BuildSideText(const Buffer &result, const std::vector<ReviewHunk> &hunks, HunkChoice choice) -> std::string
{
  std::string out;
  I32 line = 0;
  I32 line_count = (I32)result.lines.size();
  auto copy_lines = [&](I32 to) {
    if (to > line) out += result.GetRange(result.SanitizeRange({{line, 0}, {to, 0}}));
    line = std::max(line, to);
  };
  for (const ReviewHunk &h : hunks) {
    copy_lines(h.Start());
    out += ResolveReviewHunk(result, h, h.KeepFor(choice)).replacement;
    line = h.End();
  }
  // The rest, up to the end of the buffer (not just the start of the last line).
  if (line < line_count) out += result.GetRange(result.SanitizeRange({{line, 0}, {line_count, 0}}));
  return out;
}

namespace {

// One step of the side-vs-projection diff: a line on both (equal), only on
// the side, or only in the projection.
struct AlignOp
{
  I32 side = -1; // side line, or -1
  I32 proj = -1; // projected line, or -1
};

struct Projection
{
  std::string text;
  std::vector<I32> result_line; // per projected line: its result line (outside hunks)
  std::vector<int> hunk;        // per projected line: the hunk it came from, or -1
  std::vector<I32> hunk_at;     // per hunk: the projected line it starts at
};

// Lines with content: a buffer ending in '\n' has an empty last line that
// is just that newline, and the side texts don't count it either.
I32 _MaContentLines(const Buffer &buf)
{
  I32 n = (I32)buf.lines.size();
  return (n > 0 && buf.lines[n - 1].data.empty()) ? n - 1 : n;
}

auto _MaProject(const Buffer &result, const std::vector<ReviewHunk> &hunks, HunkChoice side) -> Projection
{
  Projection p;
  I32 line = 0;
  I32 content_lines = _MaContentLines(result);
  auto add_line = [&](const std::string &text, I32 result_line, int hunk) {
    p.text += text;
    p.text += '\n';
    p.result_line.push_back(result_line);
    p.hunk.push_back(hunk);
  };
  auto copy_until = [&](I32 to) {
    for (; line < to && line < content_lines; line++) {
      add_line(result.lines[line].data, line, -1);
    }
  };
  for (int i = 0; i < (int)hunks.size(); i++) {
    const ReviewHunk &h = hunks[i];
    copy_until(h.Start());
    p.hunk_at.push_back((I32)p.result_line.size());
    for (size_t s = 0; s < h.sides.size(); s++) {
      if (!(h.KeepFor(side) & KeepSide(h.sides[s].kind))) continue;
      for (I32 l = h.bounds[s]; l < h.bounds[s + 1]; l++) add_line(result.lines[l].data, -1, i);
    }
    line = h.End();
  }
  copy_until(content_lines);
  return p;
}

// Both texts compared line by line ('\n'-terminated or not), as a walk.
auto _MaDiffOps(std::string_view a, std::string_view b, I32 a_lines, I32 b_lines) -> std::vector<AlignOp>
{
  std::vector<AlignOp> ops;
  DiffParsed diff = DiffCompute(a, b, "a", "b", (long)(a_lines + b_lines + 1));
  I32 ai = 0, bi = 0;
  auto equal_until = [&](I32 a_to) {
    while (ai < a_to && ai < a_lines && bi < b_lines) ops.push_back({ai++, bi++});
  };
  for (const DiffHunk &dh : diff.diff) {
    equal_until(dh.line_from_a > 0 ? (I32)dh.line_from_a - 1 : 0);
    for (const DiffLine &l : dh.lines) {
      if (l.kind == DiffLine::Kind::ORIGINAL) {
        if (ai < a_lines && bi < b_lines) ops.push_back({ai++, bi++});
      } else if (l.kind == DiffLine::Kind::REMOVE) {
        if (ai < a_lines) ops.push_back({ai++, -1});
      } else {
        if (bi < b_lines) ops.push_back({-1, bi++});
      }
    }
  }
  if (a_lines - ai == b_lines - bi) {
    equal_until(a_lines);
  } else {
    while (ai < a_lines) ops.push_back({ai++, -1});
    while (bi < b_lines) ops.push_back({-1, bi++});
  }
  return ops;
}

I32 _MaLineCount(std::string_view s)
{
  if (s.empty()) return 0;
  I32 n = (I32)std::count(s.begin(), s.end(), '\n');
  return s.back() == '\n' ? n : n + 1;
}

} // namespace

auto AlignSide(std::string_view side_text, const Buffer &result,
               const std::vector<ReviewHunk> &hunks, HunkChoice side) -> std::vector<AlignChunk>
{
  Projection p = _MaProject(result, hunks, side);
  I32 side_lines = _MaLineCount(side_text);
  I32 proj_lines = (I32)p.result_line.size();
  std::vector<AlignOp> ops = _MaDiffOps(side_text, p.text, side_lines, proj_lines);

  std::vector<AlignChunk> chunks;
  I32 side_pos = 0;   // next side line not yet in a chunk
  I32 result_pos = 0; // next result line not yet in a chunk
  std::vector<bool> hunk_done(hunks.size(), false);
  // Projected lines of each hunk not walked yet; while one is part-way
  // through, side-only lines belong to it rather than splitting it in two.
  std::vector<I32> hunk_left(hunks.size(), 0);
  for (int h : p.hunk) {
    if (h >= 0) hunk_left[h]++;
  }
  int open_hunk = -1;

  // Opens (or extends) the chunk for the given kind, starting at the current
  // positions.
  auto chunk_for = [&](int hunk, bool equal) -> AlignChunk & {
    if (chunks.empty() || chunks.back().hunk != hunk || chunks.back().equal != equal) {
      AlignChunk c;
      c.side_from = c.side_to = side_pos;
      c.result_from = c.result_to = result_pos;
      c.hunk = hunk;
      c.equal = equal;
      if (hunk >= 0) {
        c.result_from = hunks[hunk].Start();
        c.result_to = hunks[hunk].End();
        hunk_done[hunk] = true;
      }
      chunks.push_back(c);
    }
    return chunks.back();
  };

  // A hunk that kept no lines on this side never shows up in the diff; give
  // it its (side-empty) chunk once the walk reaches where it would be.
  auto flush_empty_hunks = [&](I32 proj_line) {
    for (int h = 0; h < (int)hunks.size(); h++) {
      if (hunk_done[h] || p.hunk_at[h] > proj_line) continue;
      bool has_lines = p.hunk_at[h] < proj_lines && p.hunk[p.hunk_at[h]] == h;
      if (has_lines) continue;
      chunk_for(h, false);
      result_pos = std::max(result_pos, hunks[h].End());
    }
  };

  for (const AlignOp &op : ops) {
    if (op.proj >= 0) flush_empty_hunks(op.proj);
    int hunk = op.proj >= 0 ? p.hunk[op.proj] : (op.side >= 0 ? open_hunk : -1);
    if (hunk >= 0) {
      AlignChunk &c = chunk_for(hunk, false);
      if (op.side >= 0) c.side_to = side_pos = op.side + 1;
      result_pos = std::max(result_pos, hunks[hunk].End());
      if (op.proj >= 0) open_hunk = --hunk_left[hunk] > 0 ? hunk : -1;
      continue;
    }
    bool equal = op.side >= 0 && op.proj >= 0;
    AlignChunk &c = chunk_for(-1, equal);
    if (op.side >= 0) c.side_to = side_pos = op.side + 1;
    if (op.proj >= 0) c.result_to = result_pos = p.result_line[op.proj] + 1;
  }
  flush_empty_hunks(proj_lines);
  return chunks;
}

auto MapResultLineToSide(const std::vector<AlignChunk> &chunks, F32 line) -> F32
{
  if (chunks.empty()) return line;
  for (const AlignChunk &c : chunks) {
    if (line >= (F32)c.result_to) continue;
    if (line < (F32)c.result_from) return (F32)c.side_from;
    I32 result_len = c.result_to - c.result_from;
    I32 side_len = c.side_to - c.side_from;
    F32 t = result_len > 0 ? (line - (F32)c.result_from) / (F32)result_len : 0.0f;
    return (F32)c.side_from + t * (F32)side_len;
  }
  const AlignChunk &last = chunks.back();
  return (F32)last.side_to + (line - (F32)last.result_to);
}
