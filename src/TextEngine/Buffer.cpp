#include <cstring>
#include <algorithm>
#include <climits>
#include <atomic>
#include <cstdlib>
#include <string>
#include <cassert>
#include <vector>
#include <iterator>
#include "Basics/Utf8.hpp"
#include "Buffer.hpp"
#include "Doctor/Doctor.hpp"

static
void _BufInsertLine(Buffer &buffer, int at)
{
  buffer.lines.insert(buffer.lines.begin() + at, BufferLine());
}

// An edit from first_line to last_line (in the lines before it): lines after
// last_line keep their text, however many lines the edit adds or removes.
static
void _BufNoteEdit(Buffer &buffer, I32 first_line, I32 last_line)
{
  I32 after = (I32)buffer.lines.size() - 1 - last_line;
  buffer.unchanged_prefix = std::min(buffer.unchanged_prefix, first_line);
  buffer.unchanged_suffix = std::min(buffer.unchanged_suffix, std::max(after, 0));
}


// The characters in `line`. When Buffer counted as many as it has bytes
// (none is longer than a byte), that count, rather than walking a line that
// may be megabytes long; a line changed behind Buffer's back is counted.
static
auto _BufLineChars(const BufferLine &line) -> UZ
{
  return line.length == line.data.size() ? line.length : Utf8::LengthCStr(line.data.c_str());
}

static
auto _BufSanitizeCursor(const Buffer &buffer, BufferCurs cursor) -> BufferCurs
{
  if (cursor.line < 0) {
    cursor.line = 0;
  } else if (cursor.line >= (int)buffer.lines.size()) {
    cursor.line = (int)(buffer.lines.size()-1);
    cursor.column = (int)_BufLineChars(buffer.lines[cursor.line]);
  }

  UZ ulen = _BufLineChars(buffer.lines[cursor.line]);

  if (cursor.column < 0)
    cursor.column = 0;
  else if (cursor.column > (int)ulen)
    cursor.column = (int)ulen;
  return cursor;
}

static
auto _BufSwapRanges(BufferRange range) -> BufferRange
{
  BufferCurs temp;

  if ((range.from.line > range.to.line) || 
    ((range.from.line == range.to.line) && (range.from.column > range.to.column))) {
    temp = range.from;
    range.from = range.to;
    range.to = temp;
  }
  return range;
}

static
auto _BufSanitizeRange(const Buffer &buffer, BufferRange range) -> BufferRange 
{
  range.from = _BufSanitizeCursor(buffer, range.from);
  range.to = _BufSanitizeCursor(buffer, range.to);
  
  range = _BufSwapRanges(range);
  return range;
}

static
auto _BufUtifyCursor(const Buffer &buffer, BufferCurs cursor) -> BufferCurs 
{
  const char *line = buffer.lines[cursor.line].data.c_str();
  const char *line_original = line;
  UZ max = buffer.lines[cursor.line].data.size();
  // All one-byte characters (see _BufLineChars): the column is the byte.
  if (buffer.lines[cursor.line].length == max) {
    cursor.column = cursor.column < 0 ? (int)max : (int)std::min<UZ>((UZ)cursor.column, max);
    return cursor;
  }

  while (cursor.column-- && Utf8::NextCStr(&line, &max)) 
    ;

  cursor.column = (int)(line - line_original);
  return cursor;
}

// Gives correct offsets from UTF-8 text
static 
auto _BufUtifyRange(const Buffer &buffer, BufferRange range) -> BufferRange 
{
  range.from = _BufUtifyCursor(buffer, range.from);
  range.to   = _BufUtifyCursor(buffer, range.to);
  return range;
}

static
void _BufEraseFromLine(BufferLine &line, int from, int to)
{
  line.data.erase(from, to - from);
  line.length = Utf8::LengthCStr(line.data.c_str()); line.width = -1;
}

static
auto _BufInsert2(Buffer &buffer, BufferCurs cursor, const char *text) -> BufferCurs 
{
  buffer.dirty = true;
  BufferCurs test_cursor = _BufSanitizeCursor(buffer, cursor);
  cursor = _BufUtifyCursor(buffer, test_cursor);

  // New lines are collected and put in with one vector insert: inserting
  // them one at a time moved every later line for each, so pasting many
  // lines into a long file cost lines x lines.
  BufferLine &first = buffer.lines[cursor.line];
  std::string tail = first.data.substr(cursor.column);
  first.data.erase(cursor.column);
  std::vector<BufferLine> added;
  auto current = [&]() -> std::string & { return added.empty() ? first.data : added.back().data; };
  while (*text) {
    char c = *text;
    if (c == '\r') {
      text++;
    } else if (c == '\n') {
      text++;
      added.push_back(BufferLine());
    } else {
      const char *start = text;
      while (*text && *text != '\r' && *text != '\n') {
        text++;
      }
      current().append(start, text - start);
    }
  }
  size_t end_byte = current().size();
  current() += tail;

  first.length = Utf8::LengthCStr(first.data.c_str()); first.width = -1;
  for (BufferLine &line : added) {
    line.length = Utf8::LengthCStr(line.data.c_str()); line.width = -1;
  }
  I32 end_line = cursor.line + (I32)added.size();
  buffer.lines.insert(buffer.lines.begin() + cursor.line + 1, std::make_move_iterator(added.begin()), std::make_move_iterator(added.end()));

  // The column so far is in bytes; a cursor's is in code points.
  cursor.line = end_line;
  cursor.column = (int)Utf8::LengthCStr(buffer.lines[cursor.line].data.substr(0, end_byte).c_str());
  return cursor;
}

static
auto _BufRangeLength(const Buffer &buffer, BufferRange range) -> UZ 
{
  if (range.from.line == range.to.line) {
    return range.to.column - range.from.column;
  } else {
    UZ length = buffer.lines[range.from.line].data.size()-range.from.column+range.to.column;
    for (int i = range.from.line+1; i < range.to.line; i++) {
      length += buffer.lines[i].data.size();
    }
    return length;
  }
}

static
auto _BufMoveCursor(const Buffer &buffer, BufferCurs cursor, I32 hor, I32 ver) -> BufferCurs 
{
  cursor = _BufSanitizeCursor(buffer, cursor);
  if (cursor.column == 0 && hor < 0 && cursor.line > 0) {
    cursor.line--;
    cursor.column = (int)buffer.lines[cursor.line].length;
    return _BufMoveCursor(buffer, cursor, hor+1, 0);
  } else if (cursor.line < (int)buffer.lines.size()-1 && cursor.column >= (int)buffer.lines[cursor.line].length && hor > 0) {
    cursor.line++;
    cursor.column = 0;
    return _BufMoveCursor(buffer, cursor, hor-1, 0);
  } else {
    cursor.column += hor;
    cursor.line += ver;
    return _BufSanitizeCursor(buffer, cursor);
  }
}

auto Buffer::SanitizeRange(BufferRange range) const -> BufferRange 
{
  return ::_BufSanitizeRange(*this, range);
}

auto Buffer::SanitizeCursor(BufferCurs cursor) const -> BufferCurs 
{
  return ::_BufSanitizeCursor(*this, cursor);
}

auto Buffer::NormalizeRange(BufferRange range) const -> BufferRange 
{
  return _BufSwapRanges(range);
}

static std::atomic<U64> g_next_buffer_revision{1};
static U64 NewBufferRevision()
{
  return g_next_buffer_revision.fetch_add(1, std::memory_order_relaxed);
}

auto Buffer::Remove(BufferRange range) -> BufferCurs 
{
  revision = NewBufferRevision();
  if (Buffer::CursorsEqual(range.from, range.to)) {
    range.from = Buffer::MoveCursor(range.from, -1, 0);
  }

  this->dirty = true;
  BufferRange return_range = SanitizeRange(range);
  _BufNoteEdit(*this, std::min(return_range.from.line, return_range.to.line),
               std::max(return_range.from.line, return_range.to.line));
  range = _BufUtifyRange(*this, return_range);
  if (range.from.line == range.to.line) {
    _BufEraseFromLine(this->lines[range.from.line], range.from.column, range.to.column);
  } else {
    std::string tail = this->lines[range.to.line].data.substr(range.to.column);
    this->lines[range.from.line].data.erase(range.from.column);
    this->lines[range.from.line].data.append(tail);
    this->lines[range.from.line].length = Utf8::LengthCStr(this->lines[range.from.line].data.c_str()); this->lines[range.from.line].width = -1;

    this->lines.erase(this->lines.begin() + range.from.line + 1, this->lines.begin() + range.to.line + 1);
  }
  return return_range.from;
}

auto Buffer::Insert(BufferCurs cursor, std::string_view str) -> BufferCurs 
{
  revision = NewBufferRevision();
  if (str.empty()) return cursor;
  BufferCurs at = SanitizeCursor(cursor);
  _BufNoteEdit(*this, at.line, at.line);
  std::string copy{str};

  return _BufInsert2(*this, cursor, copy.c_str());
}

auto Buffer::GetRange(BufferRange range) const -> std::string
{
  std::string buf;

  int overline = _BufSwapRanges(range).to.line > (int)this->lines.size();
  range = _BufUtifyRange(*this, this->SanitizeRange(range));

  UZ range_len = _BufRangeLength(*this, range);
  UZ buf_len = range_len+(range.to.line-range.from.line)+2;
  buf.reserve(buf_len);

  if (range.from.line == range.to.line) {
    buf.append(this->lines[range.from.line].data.c_str()+range.from.column, range_len);
  } else {
    buf.append(this->lines[range.from.line].data.c_str()+range.from.column);
    buf += '\n';

    for (int i = range.from.line+1; i < range.to.line; ++i) {
      buf.append(this->lines[i].data.c_str(), this->lines[i].data.size());
      buf += '\n';
    }

    buf.append(this->lines[range.to.line].data, 0, range.to.column);
  }

  if (overline) 
    buf += '\n';

  return buf;
}

auto Buffer::GetLineText(I32 line, I32 from, I32 to) const -> std::string_view
{
  BufferRange range = _BufUtifyRange(*this, this->SanitizeRange({BufferCurs{line, from}, BufferCurs{line, to}}));
  if (range.from.line != range.to.line) return {};
  return std::string_view(this->lines[range.from.line].data).substr(range.from.column, range.to.column - range.from.column);
}

auto Buffer::GetChar(BufferCurs at) const -> int 
{
  if (at.line < 0)
    return 0;
  else if (at.line >= (int)this->lines.size())
    return 0;
  else if (at.column < 0)
    return 0;
  else if (at.column == (int)this->lines[at.line].data.size())
  {
    // NOTE: We shouldn't report a newline on the last line.
    if (at.line == (int)this->lines.size()-1)
      return 0;
    else
      return '\n';
  }
  else if (at.column > (int)this->lines[at.line].data.size())
    return 0;
  at = _BufUtifyCursor(*this, at);
  UZ max = this->lines[at.line].data.size()-at.column;
  const char *l = &this->lines[at.line].data[at.column];
  return Utf8::NextCStr(&l, &max);
}

// Steps one byte (a line's end counts as one, its newline). The cursor's
// column is in characters: it moves on once the last byte of a glyph is
// passed, so a multi-byte character is one column.
auto Buffer::NextByteIter(BufferByteIter &iter) const -> void
{
  auto glyph_at = [&](IZ line, IZ index) -> IZ {
    const std::string &data = lines[line].data;
    return (IZ)Utf8::GlyphLengthIn(data.data() + index, data.size() - index);
  };
  if (!iter.started) {
    iter.started = true;
    iter.remaining_for_column = glyph_at(iter.cursor.line, iter.index_for_line);
  }

  if (iter.index_for_line < (IZ)lines[iter.cursor.line].data.size()) {
    iter.index_for_line += 1;
    if (--iter.remaining_for_column <= 0) {
      iter.cursor.column += 1;
      iter.remaining_for_column = glyph_at(iter.cursor.line, iter.index_for_line);
    }
  } else if (iter.cursor.line+1 < (IZ)lines.size()) {
    iter.index_for_line = 0;
    iter.cursor.line++;
    iter.cursor.column = 0;
    iter.remaining_for_column = glyph_at(iter.cursor.line, 0);
  }
}

auto Buffer::MoveCursor(BufferCurs cursor, I32 hor, I32 ver) const -> BufferCurs 
{
  return _BufMoveCursor(*this, cursor, hor, ver);
}

auto Buffer::GetWholeRange() const -> BufferRange
{
  return {{}, GetEndCursor()};
}

auto Buffer::GetEndCursor() const -> BufferCurs
{
  if (this->lines.size() == 0) {
    return {0, 0};
  }

  return {(I32)this->lines.size()-1, (I32)this->lines[this->lines.size()-1].length};
}

auto Buffer::GetPreRange(BufferCurs cursor) const -> BufferRange
{
  cursor = SanitizeCursor(cursor);

  BufferRange result = {};
  result.from = cursor;
  result.to = cursor;
  result.from.column = 0;
  return result;
}

auto Buffer::GetPostRange(BufferCurs cursor) const -> BufferRange 
{
  cursor = SanitizeCursor(cursor);

  BufferRange result = {};
  result.from = cursor;
  result.to = cursor;
  result.to.column = this->lines[cursor.line].length;
  return result;
}

auto Buffer::GetLineRangeInside(I32 line) const -> BufferRange
{
  if (line < 0 || line >= (I32)this->lines.size()) {
    Doctor::Fatal("Buffer: Out of bounds line %d\n", line);
  }

  return {
    {line, 0},
    {line, (I32)this->lines[line].length}
  };
}

auto Buffer::GetLineRange(I32 line) const -> BufferRange
{
  return SanitizeRange({
    {line, 0},
    {line+1, 0}
  });
}

bool Buffer::TryMoveCursor(BufferCurs &cursor, int hor, int ver) const
{
  BufferCurs prev_cursor = cursor;
  cursor = _BufMoveCursor(*this, cursor, hor, ver);
  return !Buffer::CursorsEqual(prev_cursor, cursor);
}

bool Buffer::IsValid() const 
{
  return this->lines.size() > 0;
}

auto Buffer::LineLength(int line) const -> int 
{
  if (line >= 0 && line < (int)this->lines.size())
    return (int)_BufLineChars(this->lines[line]);
  else
    return 0;
}

auto Buffer::CursorCmp(BufferCurs a, BufferCurs b) -> int 
{
  if (a.line == b.line && a.column == b.column)
    return 0;
  else if ((a.line == b.line && a.column < b.column) || (a.line < b.line))
    return -1;
  else
    return 1;
}

auto Buffer::CursorRemoveRange(BufferCurs cursor) const -> BufferRange
{
  return {_BufMoveCursor(*this, cursor, -1, 0), cursor};
}

bool Buffer::CursorsEqual(BufferCurs a, BufferCurs b)
{
  return a.line == b.line && a.column == b.column;
}

bool Buffer::RangeEmpty(BufferRange range)
{
  return Buffer::CursorsEqual(range.from, range.to);
}

Buffer::Buffer() 
{
  revision = NewBufferRevision();
  _BufInsertLine(*this, 0);
}

Buffer::~Buffer() {}

auto Buffer::MarkUnchanged() -> void
{
  this->unchanged_prefix = INT32_MAX;
  this->unchanged_suffix = INT32_MAX;
}


auto Buffer::CursorToByteOffset(BufferCurs cursor) const -> U64
{
  cursor = SanitizeCursor(cursor);
  U64 offset = 0;
  for (int i = 0; i < cursor.line && i < (int)lines.size(); i++) {
    offset += lines[i].data.size() + 1; // line bytes plus '\n'
  }
  if (cursor.line >= 0 && cursor.line < (int)lines.size()) {
    BufferCurs utified = _BufUtifyCursor(*this, cursor);
    offset += utified.column;
  }
  return offset;
}

auto Buffer::ByteOffsetToCursor(U64 byte_offset) const -> BufferCurs
{
  if (lines.size() == 0) return {};

  U64 accumulated = 0;
  for (int i = 0; i < (int)lines.size(); i++) {
    U64 line_bytes = lines[i].data.size() + 1; // +1 for '\n'
    if (accumulated + line_bytes > byte_offset || i == (int)lines.size() - 1) {
      U64 col_byte = byte_offset - accumulated;
      if (col_byte > lines[i].data.size()) col_byte = lines[i].data.size();
      int rune_col = (int)Utf8::Length(std::string_view(lines[i].data.c_str(), col_byte));
      return { i, rune_col };
    }
    accumulated += line_bytes;
  }
  // Past end
  int last = (int)lines.size() - 1;
  return { last, (int)lines[last].length };
}
