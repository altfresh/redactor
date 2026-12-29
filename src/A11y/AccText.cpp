#include "A11y/AccText.hpp"
#include <algorithm>
#include <cctype>

void AccText::EnsurePrefix() const
{
  if (prefix_rev_ == buf->revision && !prefix_.empty()) return;
  prefix_.clear();
  I64 off = 0;
  UZ n = buf->lines.size();
  prefix_.reserve(n + 1);
  for (UZ i = 0; i < n; i++)
  {
    prefix_.push_back(off);
    off += (I64)buf->lines[i].length + 1;  // +1 for the '\n' separator
  }
  prefix_.push_back(off);  // sentinel: one past the last line's start
  prefix_rev_ = buf->revision;
}

I64 AccText::OffsetAtLine(I64 line) const
{
  EnsurePrefix();
  if (line < 0) line = 0;
  if ((UZ)line >= prefix_.size()) line = (I64)prefix_.size() - 1;
  return prefix_[line];
}

I64 AccText::LineCount() const
{
  return (I64)buf->lines.size();
}

I64 AccText::OffsetOf(BufferCurs c) const
{
  if (c.line < 0) return 0;
  if (c.line >= (int)buf->lines.size()) return CharacterCount();
  return OffsetAtLine(c.line) + c.column;
}

BufferCurs AccText::CursorAt(I64 offset) const
{
  I64 line = LineAtOffset(offset);
  I64 col = offset - OffsetAtLine(line);
  I64 len = buf->LineLength((I32)line);
  if (col < 0) col = 0;
  if (col > len) col = len;  // offset at the '\n' maps to end of line
  return BufferCurs{(int)line, (int)col};
}

I64 AccText::CharacterCount() const
{
  UZ n = buf->lines.size();
  if (n == 0) return 0;
  // last line's start + its length (no trailing newline counted past the end)
  return OffsetAtLine((I64)n - 1) + (I64)buf->lines[n - 1].length;
}

I64 AccText::LineAtOffset(I64 offset) const
{
  EnsurePrefix();
  if (offset <= 0) return 0;
  I64 last = (I64)buf->lines.size() - 1;
  if (last < 0) return 0;
  // prefix_ has lines.size()+1 entries; find greatest line whose start <= offset
  UZ lo = 0, hi = buf->lines.size();  // search in [0, nlines]
  // upper_bound on prefix_ for offset, then step back one.
  auto it = std::upper_bound(prefix_.begin(), prefix_.end(), offset);
  I64 idx = (I64)(it - prefix_.begin()) - 1;
  if (idx < 0) idx = 0;
  if (idx > last) idx = last;
  (void)lo; (void)hi;
  return idx;
}

std::string AccText::GetText(I64 start, I64 end) const
{
  I64 cc = CharacterCount();
  start = std::clamp<I64>(start, 0, cc);
  end = std::clamp<I64>(end, 0, cc);
  if (end <= start) return {};
  BufferRange r{CursorAt(start), CursorAt(end)};
  return buf->GetRange(r);
}

I64 AccText::CaretOffset() const
{
  return OffsetOf(caret->Caret());
}

bool AccText::SetCaretOffset(I64 offset)
{
  return caret->SetCaret(CursorAt(offset));
}

void AccText::GetSelection(I64 *start, I64 *end) const
{
  I64 a = OffsetOf(caret->Anchor());
  I64 b = OffsetOf(caret->Caret());
  if (a > b) std::swap(a, b);
  if (start) *start = a;
  if (end) *end = b;
}

bool AccText::SetSelection(I64 start, I64 end)
{
  return caret->SetSelection(CursorAt(start), CursorAt(end));
}

void AccText::LineRange(I64 line, I64 *start, I64 *end) const
{
  I64 s = OffsetAtLine(line);
  I64 e = s + buf->LineLength((I32)line);
  if (start) *start = s;
  if (end) *end = e;
}

// Word-char test matching the editor's _IsWordChar (Editor.cpp).
static bool IsWordChar(int c)
{
  return std::isalnum((unsigned char)c) || c == '_';
}

void AccText::RangeAtOffset(I64 offset, Granularity g, I64 *start, I64 *end) const
{
  I64 cc = CharacterCount();
  offset = std::clamp<I64>(offset, 0, cc);

  if (g == GRAN_CHAR)
  {
    if (start) *start = offset;
    if (end) *end = std::min<I64>(offset + 1, cc);
    return;
  }

  if (g == GRAN_LINE || g == GRAN_PARAGRAPH)
  {
    I64 line = LineAtOffset(offset);
    LineRange(line, start, end);
    return;
  }

  // GRAN_WORD: mirror the editor's _EdSelectWordAt — a run of same word-class
  // characters (word vs non-word), bounded to the current line.
  BufferCurs cur = CursorAt(offset);
  I64 line = cur.line;
  I64 lineStart = OffsetAtLine(line);
  I64 lineEnd = lineStart + buf->LineLength((I32)line);

  if (offset >= lineEnd)  // at end of line / on the newline
  {
    if (start) *start = offset;
    if (end) *end = std::min<I64>(offset + 1, cc);
    return;
  }

  std::string lineText = GetText(lineStart, lineEnd);
  // Build character offsets within the line (chars, UTF-8 aware via buffer).
  I64 col = offset - lineStart;
  // Walk the line's characters using the buffer so multi-byte chars count as 1.
  // Re-fetch per-character class using BufferCurs stepping.
  auto classAt = [&](I64 c) -> int {
    BufferCurs bc{(int)line, (int)c};
    return IsWordChar(buf->GetChar(bc)) ? 1 : 0;
  };
  int cls = classAt(col);
  I64 s = col, e = col;
  while (s > 0 && classAt(s - 1) == cls) s--;
  I64 llen = buf->LineLength((I32)line);
  while (e < llen && classAt(e) == cls) e++;
  if (start) *start = lineStart + s;
  if (end) *end = lineStart + e;
}
