#include "Diff.hpp"
#include <stdexcept>
#include <algorithm>

struct Line
{
  enum class Kind {
    FILE_A,
    FILE_B,
  };

  std::string value;
};

struct Lexer
{
  std::string_view src;
  IZ i=0;
  IZ line=0;
  IZ column=0;

  Lexer(std::string_view source) : src(source)
  {}

  auto Error(std::string_view msg) -> void
  {
    throw ParsingError(line, column, msg);
  }

  auto Get(IZ p) -> char
  {
    if ((i+p)>=(IZ)src.size()) {
      return 0;
    }
    return src.data()[i+p];
  }

  auto Next(IZ p) -> void
  {
    while (p--)
    {
      column++;
      if (Get(0) == '\n') {
        line++;
        column = 0;
      }
      if (i<(IZ)src.size()) {
        i++;
      }
    }
  }

  auto GetNumber() -> IZ 
  {
    IZ result = 0;
    if (!isdigit(Get(0))) {
      Error("Expected a digit");
    }

    while (isdigit(Get(0))) {
      result = result*10 + (Get(0)-'0');
      Next(1);
    }
    return result;
  }

  auto GetToken() -> std::string
  {
    while (isspace(Get(0))) {
      Next(1);
    }

    if (Get(0) == '\0') {
      Error("Unexpected EOF");
    }
   
    std::string value;
    while (!isspace(Get(0))) {
      value += Get(0);
      Next(1);
    }

    return value;
  }

  auto GetLine() -> std::string
  {
    std::string s;

    while (Get(0) && Get(0) != '\n') {
      s += Get(0);
      Next(1);
    }
    Next(1);

    return s;
  }

  auto NextLine() -> void
  {
    while (Get(0) && Get(0) != '\n') {
      Next(1);
    }
    Next(1);
  }

  auto SkipSpaces() -> void
  {
    while (isspace(Get(0))) {
      Next(1);
    }
  }
};

auto DiffParse(std::string_view diff) -> DiffParsed
{
  DiffParsed result;
  DiffHunk current_hunk;
  bool in_hunk = false;

  size_t pos = 0;
  while (pos < diff.size()) {
    size_t next_newline = diff.find('\n', pos);
    std::string_view line = (next_newline == std::string_view::npos)
      ? diff.substr(pos)
      : diff.substr(pos, next_newline - pos);
    
    pos = (next_newline == std::string_view::npos) ? diff.size() : next_newline + 1;

    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }

    if (line.rfind("--- ", 0) == 0) {
      if (in_hunk) {
        result.diff.push_back(std::move(current_hunk));
        current_hunk = {};
        in_hunk = false;
      }
      std::string_view f = line.substr(4);
      while (!f.empty() && (f.front() == ' ' || f.front() == '\t')) f.remove_prefix(1);
      size_t tab = f.find('\t');
      if (tab != std::string_view::npos) f = f.substr(0, tab);
      result.file_a = std::string(f);
      continue;
    }

    if (line.rfind("+++ ", 0) == 0) {
      if (in_hunk) {
        result.diff.push_back(std::move(current_hunk));
        current_hunk = {};
        in_hunk = false;
      }
      std::string_view f = line.substr(4);
      while (!f.empty() && (f.front() == ' ' || f.front() == '\t')) f.remove_prefix(1);
      size_t tab = f.find('\t');
      if (tab != std::string_view::npos) f = f.substr(0, tab);
      result.file_b = std::string(f);
      continue;
    }

    if (line.rfind("@@ ", 0) == 0 || line.rfind("@@-", 0) == 0 || (line.size() >= 2 && line[0] == '@' && line[1] == '@')) {
      if (in_hunk) {
        result.diff.push_back(std::move(current_hunk));
        current_hunk = {};
      }
      in_hunk = true;

      // Parse hunk header: @@ -from,count +from,count @@
      size_t at2 = line.find("@@", 2);
      std::string_view hdr = (at2 != std::string_view::npos) ? line.substr(2, at2 - 2) : line.substr(2);
      
      size_t minus = hdr.find('-');
      size_t plus = hdr.find('+');
      if (minus != std::string_view::npos && plus != std::string_view::npos) {
        std::string_view part_a = hdr.substr(minus + 1, plus - (minus + 1));
        std::string_view part_b = hdr.substr(plus + 1);

        auto parse_range = [](std::string_view s, IZ &from, IZ &to) {
          while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
          size_t comma = s.find(',');
          if (comma != std::string_view::npos) {
            from = std::strtol(std::string(s.substr(0, comma)).c_str(), nullptr, 10);
            IZ count = std::strtol(std::string(s.substr(comma + 1)).c_str(), nullptr, 10);
            to = from + count;
          } else {
            from = std::strtol(std::string(s).c_str(), nullptr, 10);
            to = from + 1;
          }
        };

        parse_range(part_a, current_hunk.line_from_a, current_hunk.line_to_a);
        parse_range(part_b, current_hunk.line_from_b, current_hunk.line_to_b);
      }
      continue;
    }

    if (in_hunk) {
      if (line.empty()) {
        current_hunk.lines.push_back({ DiffLine::Kind::ORIGINAL, "" });
      } else if (line[0] == '+') {
        current_hunk.lines.push_back({ DiffLine::Kind::ADD, std::string(line.substr(1)) });
      } else if (line[0] == '-') {
        current_hunk.lines.push_back({ DiffLine::Kind::REMOVE, std::string(line.substr(1)) });
      } else if (line[0] == ' ') {
        current_hunk.lines.push_back({ DiffLine::Kind::ORIGINAL, std::string(line.substr(1)) });
      } else if (line[0] == '\\') {
        // \ No newline at end of file
        continue;
      } else {
        // Metadata or other header - end hunk
        result.diff.push_back(std::move(current_hunk));
        current_hunk = {};
        in_hunk = false;
      }
    }
  }

  if (in_hunk) {
    result.diff.push_back(std::move(current_hunk));
  }

  return result;
}

// Line diff: Myers' O(ND) algorithm (E. Myers, 1986). The common prefix and
// suffix are trimmed first. If the edit distance of the remaining middle
// exceeds kMaxEditDistance, the middle is reported as one deletion block and
// one insertion block. That is still a valid diff, just not minimal.

namespace {

enum class EditOp : uint8_t { EQUAL, REMOVE, ADD };

struct Edit
{
  EditOp op;
  IZ a; // index into the old lines (EQUAL, REMOVE), otherwise -1
  IZ b; // index into the new lines (EQUAL, ADD), otherwise -1
};

constexpr IZ kMaxEditDistance = 1000;

auto SplitLines(std::string_view text) -> std::vector<std::string_view>
{
  // Each line keeps its trailing '\n'. The last line may lack one.
  std::vector<std::string_view> lines;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    size_t end = (nl == std::string_view::npos) ? text.size() : nl + 1;
    lines.push_back(text.substr(pos, end - pos));
    pos = end;
  }
  return lines;
}

// Diffs a[a0 .. a0+n) against b[b0 .. b0+m) and appends absolute indices to
// out. Returns false if the edit distance exceeds kMaxEditDistance.
auto MyersDiffRange(const std::vector<std::string_view> &a, IZ a0, IZ n,
                    const std::vector<std::string_view> &b, IZ b0, IZ m,
                    std::vector<Edit> &out) -> bool
{
  const IZ max = n + m;
  const IZ offset = max + 1;
  std::vector<IZ> v(2 * max + 3, 0); // furthest x on diagonal k is v[k + offset]
  auto V = [&](IZ k) -> IZ & { return v[k + offset]; };

  // history[d][k + d] is v[k] as it was after round d.
  std::vector<std::vector<IZ>> history;

  for (IZ d = 0; d <= max; d++) {
    for (IZ k = -d; k <= d; k += 2) {
      IZ x = (k == -d || (k != d && V(k - 1) < V(k + 1))) ? V(k + 1) : V(k - 1) + 1;
      IZ y = x - k;
      while (x < n && y < m && a[a0 + x] == b[b0 + y]) {
        x++;
        y++;
      }
      V(k) = x;

      if (x >= n && y >= m) {
        // Walk back through the saved rounds to recover the edit script.
        std::vector<Edit> reversed;
        IZ cx = n, cy = m;
        for (IZ r = d; r > 0; r--) {
          const std::vector<IZ> &prev = history[r - 1];
          auto P = [&](IZ pk) -> IZ { return prev[pk + r - 1]; };
          IZ ck = cx - cy;
          IZ prev_k = (ck == -r || (ck != r && P(ck - 1) < P(ck + 1))) ? ck + 1 : ck - 1;
          IZ prev_x = P(prev_k);
          IZ prev_y = prev_x - prev_k;
          while (cx > prev_x && cy > prev_y) {
            reversed.push_back({EditOp::EQUAL, a0 + cx - 1, b0 + cy - 1});
            cx--;
            cy--;
          }
          if (prev_k == ck + 1) {
            reversed.push_back({EditOp::ADD, -1, b0 + prev_y});
          } else {
            reversed.push_back({EditOp::REMOVE, a0 + prev_x, -1});
          }
          cx = prev_x;
          cy = prev_y;
        }
        while (cx > 0 && cy > 0) {
          reversed.push_back({EditOp::EQUAL, a0 + cx - 1, b0 + cy - 1});
          cx--;
          cy--;
        }
        out.insert(out.end(), reversed.rbegin(), reversed.rend());
        return true;
      }
    }

    if (d >= kMaxEditDistance) {
      return false;
    }
    std::vector<IZ> snapshot(2 * d + 1);
    for (IZ k = -d; k <= d; k++) {
      snapshot[k + d] = V(k);
    }
    history.push_back(std::move(snapshot));
  }
  return false;
}

auto DiffLines(const std::vector<std::string_view> &a, const std::vector<std::string_view> &b) -> std::vector<Edit>
{
  const IZ n = (IZ)a.size();
  const IZ m = (IZ)b.size();

  IZ prefix = 0;
  while (prefix < n && prefix < m && a[prefix] == b[prefix]) {
    prefix++;
  }
  IZ suffix = 0;
  while (suffix < n - prefix && suffix < m - prefix && a[n - 1 - suffix] == b[m - 1 - suffix]) {
    suffix++;
  }

  std::vector<Edit> edits;
  for (IZ i = 0; i < prefix; i++) {
    edits.push_back({EditOp::EQUAL, i, i});
  }

  const IZ middle_n = n - prefix - suffix;
  const IZ middle_m = m - prefix - suffix;
  std::vector<Edit> middle;
  if (!MyersDiffRange(a, prefix, middle_n, b, prefix, middle_m, middle)) {
    middle.clear();
    for (IZ i = 0; i < middle_n; i++) {
      middle.push_back({EditOp::REMOVE, prefix + i, -1});
    }
    for (IZ j = 0; j < middle_m; j++) {
      middle.push_back({EditOp::ADD, -1, prefix + j});
    }
  }
  edits.insert(edits.end(), middle.begin(), middle.end());

  for (IZ i = 0; i < suffix; i++) {
    edits.push_back({EditOp::EQUAL, n - suffix + i, m - suffix + i});
  }
  return edits;
}

// Formats the edits as unified-diff hunks with ctxlen lines of context.
// Hunk headers follow git's convention: an empty side is written with the
// line number before it, and a count of 0.
auto FormatHunks(const std::vector<std::string_view> &a, const std::vector<std::string_view> &b,
                 const std::vector<Edit> &edits, long ctxlen) -> std::string
{
  const size_t ctx = ctxlen > 0 ? (size_t)ctxlen : 0;

  std::vector<size_t> changes;
  for (size_t i = 0; i < edits.size(); i++) {
    if (edits[i].op != EditOp::EQUAL) {
      changes.push_back(i);
    }
  }

  std::string out;
  size_t counted = 0; // edits[0 .. counted) are included in the line counts below
  IZ old_before = 0;
  IZ new_before = 0;

  size_t ci = 0;
  while (ci < changes.size()) {
    // Changes separated by no more than 2 * ctx equal lines share a hunk.
    size_t first = changes[ci];
    size_t last = first;
    size_t cj = ci + 1;
    while (cj < changes.size() && changes[cj] - last - 1 <= 2 * ctx) {
      last = changes[cj];
      cj++;
    }

    size_t lo = first;
    while (lo > 0 && first - lo < ctx && edits[lo - 1].op == EditOp::EQUAL) {
      lo--;
    }
    size_t hi = last + 1;
    while (hi < edits.size() && hi - (last + 1) < ctx && edits[hi].op == EditOp::EQUAL) {
      hi++;
    }

    for (; counted < lo; counted++) {
      if (edits[counted].op != EditOp::ADD) old_before++;
      if (edits[counted].op != EditOp::REMOVE) new_before++;
    }
    IZ old_count = 0;
    IZ new_count = 0;
    for (size_t i = lo; i < hi; i++) {
      if (edits[i].op != EditOp::ADD) old_count++;
      if (edits[i].op != EditOp::REMOVE) new_count++;
    }
    IZ old_start = old_count > 0 ? old_before + 1 : old_before;
    IZ new_start = new_count > 0 ? new_before + 1 : new_before;

    char hdr[128];
    snprintf(hdr, sizeof(hdr), "@@ -%ld,%ld +%ld,%ld @@\n", (long)old_start, (long)old_count, (long)new_start, (long)new_count);
    out += hdr;

    for (size_t i = lo; i < hi; i++) {
      const Edit &e = edits[i];
      std::string_view text = e.op == EditOp::ADD ? b[e.b] : a[e.a];
      switch (e.op) {
        case EditOp::EQUAL:  out += ' '; break;
        case EditOp::REMOVE: out += '-'; break;
        case EditOp::ADD:    out += '+'; break;
      }
      out += text;
      if (text.back() != '\n') {
        out += "\n\\ No newline at end of file\n";
      }
    }

    ci = cj;
  }
  return out;
}

} // namespace

auto DiffComputeUnified(std::string_view text_a, std::string_view text_b, std::string_view file_a, std::string_view file_b, long ctxlen) -> std::string
{
  auto a = SplitLines(text_a);
  auto b = SplitLines(text_b);
  std::string hunks = FormatHunks(a, b, DiffLines(a, b), ctxlen);
  if (hunks.empty()) {
    return "";
  }

  std::string full_diff;
  full_diff += "--- " + std::string(file_a) + "\n";
  full_diff += "+++ " + std::string(file_b) + "\n";
  full_diff += hunks;
  return full_diff;
}

auto DiffCompute(std::string_view text_a, std::string_view text_b, std::string_view file_a, std::string_view file_b, long ctxlen) -> DiffParsed
{
  std::string unified = DiffComputeUnified(text_a, text_b, file_a, file_b, ctxlen);
  if (unified.empty()) {
    DiffParsed res;
    res.file_a = std::string(file_a);
    res.file_b = std::string(file_b);
    return res;
  }
  return DiffParse(unified);
}

auto ComputeGutterDiff(std::string_view baseline_text, std::string_view current_text, size_t current_line_count) -> std::vector<GutterDiffKind>
{
  std::vector<GutterDiffKind> result(current_line_count, GutterDiffKind::NONE);
  if (baseline_text == current_text || current_line_count == 0) {
    return result;
  }

  DiffParsed diff = DiffCompute(baseline_text, current_text, "a", "b", 0);
  for (const auto &hunk : diff.diff) {
    IZ b_idx = hunk.line_from_b - 1;

    size_t i = 0;
    while (i < hunk.lines.size()) {
      if (hunk.lines[i].kind == DiffLine::Kind::ORIGINAL) {
        b_idx++;
        i++;
      } else {
        size_t rem_count = 0;
        size_t add_count = 0;
        while (i < hunk.lines.size() && hunk.lines[i].kind != DiffLine::Kind::ORIGINAL) {
          if (hunk.lines[i].kind == DiffLine::Kind::REMOVE) rem_count++;
          else if (hunk.lines[i].kind == DiffLine::Kind::ADD) add_count++;
          i++;
        }

        if (rem_count > 0 && add_count > 0) {
          size_t mod_count = std::min(rem_count, add_count);
          for (size_t m = 0; m < mod_count && (b_idx + (IZ)m) < (IZ)result.size(); m++) {
            if (b_idx + (IZ)m >= 0) result[b_idx + m] = GutterDiffKind::MODIFIED;
          }
          for (size_t a = mod_count; a < add_count && (b_idx + (IZ)a) < (IZ)result.size(); a++) {
            if (b_idx + (IZ)a >= 0) result[b_idx + a] = GutterDiffKind::ADDED;
          }
          if (rem_count > add_count && (b_idx + (IZ)add_count) < (IZ)result.size() && (b_idx + (IZ)add_count) >= 0) {
            if (result[b_idx + add_count] == GutterDiffKind::NONE) {
              result[b_idx + add_count] = GutterDiffKind::DELETED;
            }
          }
          b_idx += add_count;
        } else if (add_count > 0) {
          for (size_t a = 0; a < add_count && (b_idx + (IZ)a) < (IZ)result.size(); a++) {
            if (b_idx + (IZ)a >= 0) result[b_idx + a] = GutterDiffKind::ADDED;
          }
          b_idx += add_count;
        } else if (rem_count > 0) {
          IZ target_l = std::clamp<IZ>(b_idx, 0, (IZ)result.size() - 1);
          if (target_l >= 0 && target_l < (IZ)result.size()) {
            if (result[target_l] == GutterDiffKind::NONE) {
              result[target_l] = GutterDiffKind::DELETED;
            }
          }
        }
      }
    }
  }

  return result;
}