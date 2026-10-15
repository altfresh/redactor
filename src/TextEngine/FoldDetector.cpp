#include "FoldDetector.hpp"
#include "TextEngine/Buffer.hpp"
#include <vector>
#include <stack>
#include <string>
#include <algorithm>

// Returns the indentation depth of a line (number of leading spaces, tabs=4)
static int LineIndent(const Buffer &buf, I32 line)
{
  int indent = 0;
  int len = buf.LineLength(line);
  for (int c = 0; c < len; c++) {
    int ch = buf.GetChar({line, c});
    if (ch == ' ') indent++;
    else if (ch == '\t') indent += 4;
    else break;
  }
  return indent;
}

// Is this line all whitespace?
static bool LineIsBlank(const Buffer &buf, I32 line)
{
  int len = buf.LineLength(line);
  for (int c = 0; c < len; c++) {
    int ch = buf.GetChar({line, c});
    if (ch != ' ' && ch != '\t') return false;
  }
  return true;
}

// Returns first non-whitespace char of line, or 0
static int LineFirstChar(const Buffer &buf, I32 line)
{
  int len = buf.LineLength(line);
  for (int c = 0; c < len; c++) {
    int ch = buf.GetChar({line, c});
    if (ch != ' ' && ch != '\t') return ch;
  }
  return 0;
}

// Returns markdown heading level (1-6), or 0 if not a heading
static int MdHeadingLevel(const Buffer &buf, I32 line)
{
  int len = buf.LineLength(line);
  int level = 0;
  for (int c = 0; c < len && c < 6; c++) {
    if (buf.GetChar({line, c}) == '#') level++;
    else break;
  }
  // Must be followed by space or end-of-line
  if (level > 0 && level < len) {
    int ch = buf.GetChar({line, level});
    if (ch != ' ' && ch != '\t') return 0;
  }
  return level;
}

auto DetectFoldRanges(const Buffer &buf) -> std::vector<FoldRange>
{
  std::vector<FoldRange> ranges;
  int n = (int)buf.lines.size();
  if (n < 2) return ranges;

  // --- Strategy 1: Brace-matching ({...}) ---
  // Track the line where each '{' appears; when we find matching '}',
  // emit a FoldRange if the block spans at least 2 lines.
  struct BraceEntry { I32 line; int depth; };
  std::stack<BraceEntry> brace_stack;

  for (I32 l = 0; l < n; l++) {
    int len = buf.LineLength(l);
    for (int c = 0; c < len; c++) {
      int ch = buf.GetChar({l, c});
      if (ch == '{') {
        brace_stack.push({l, (int)brace_stack.size()});
      } else if (ch == '}' && !brace_stack.empty()) {
        auto entry = brace_stack.top();
        brace_stack.pop();
        if (l > entry.line + 1) {
          ranges.push_back({entry.line, l});
        }
      }
    }
  }

  // --- Strategy 2: Markdown heading sections ---
  // A heading at level N folds everything until the next heading of level <= N.
  {
    for (I32 l = 0; l < n - 1; l++) {
      int level = MdHeadingLevel(buf, l);
      if (level == 0) continue;

      // Find the end: next heading of same or higher level
      I32 end = n - 1;
      for (I32 l2 = l + 1; l2 < n; l2++) {
        int lvl2 = MdHeadingLevel(buf, l2);
        if (lvl2 > 0 && lvl2 <= level) {
          end = l2 - 1;
          break;
        }
      }
      // Skip trailing blank lines
      while (end > l && LineIsBlank(buf, end)) end--;
      if (end > l) {
        ranges.push_back({l, end});
      }
    }
  }

  // --- Strategy 3: Indentation-based (for Python, YAML, etc.) ---
  // When a line's indent increases, track the block until indent returns.
  // Emit if the block is >= 3 lines.
  {
    struct IndentBlock {
      I32 start_line;
      int indent;
    };
    std::vector<IndentBlock> stack;

    I32 prev_line = -1;
    int prev_indent = 0;

    for (I32 l = 0; l < n; l++) {
      if (LineIsBlank(buf, l)) continue;

      int indent = LineIndent(buf, l);

      if (prev_line != -1) {
        if (indent > prev_indent) {
          int prev_ch = LineFirstChar(buf, prev_line);
          if (prev_ch != '{' && prev_ch != '}') {
            stack.push_back({prev_line, prev_indent});
          }
        } else {
          while (!stack.empty() && stack.back().indent >= indent) {
            IndentBlock top = stack.back();
            stack.pop_back();
            if (prev_line > top.start_line + 1) {
              ranges.push_back({top.start_line, prev_line});
            }
          }
        }
      }

      prev_line = l;
      prev_indent = indent;
    }

    if (prev_line != -1) {
      while (!stack.empty()) {
        IndentBlock top = stack.back();
        stack.pop_back();
        if (prev_line > top.start_line + 1) {
          ranges.push_back({top.start_line, prev_line});
        }
      }
    }
  }

  // Deduplicate / remove overlapping short blocks.
  // Sort by start line, then end line desc, remove duplicates.
  std::sort(ranges.begin(), ranges.end(), [](const FoldRange &a, const FoldRange &b){
    if (a.start_line != b.start_line) return a.start_line < b.start_line;
    return a.end_line > b.end_line; // larger block first
  });

  // Remove exact duplicates
  ranges.erase(std::unique(ranges.begin(), ranges.end(), [](const FoldRange &a, const FoldRange &b){
    return a.start_line == b.start_line && a.end_line == b.end_line;
  }), ranges.end());

  return ranges;
}
