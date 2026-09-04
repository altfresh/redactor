#include <cstring>
#include <cstdlib>
#include <string>
#include <cassert>
#include "Basics/Utf8.hpp"
#include "Buffer.hpp"
#include "Doctor/Doctor.hpp"

#define LINE_REALLOC_PERIOD 1024
#define LINES_REALLOC_PERIOD 32

static 
void _BufAddLine(Buffer &buffer)
{
  if (buffer.line_count % LINES_REALLOC_PERIOD == 0) {
    BufferLine *new_lines = (BufferLine *)realloc(buffer.lines, sizeof(BufferLine)*(buffer.line_count+LINES_REALLOC_PERIOD));
    if (!new_lines) return;
    buffer.lines = new_lines;
  }
  buffer.line_count += 1;
}

static
void _BufInsertLine(Buffer &buffer, int at)
{
  _BufAddLine(buffer);
  memmove(buffer.lines+at+1, buffer.lines+at, sizeof(BufferLine)*(buffer.line_count-at-1));
  buffer.lines[at].data = (char *)calloc(1, LINE_REALLOC_PERIOD+1 /* plus sentinel */);
  buffer.lines[at].length = 0;
  buffer.lines[at].size = 0;
}

static
void _BufRemoveLIne(Buffer &buffer, int at)
{
  free(buffer.lines[at].data);
  memmove(buffer.lines+at, buffer.lines+at+1, sizeof(BufferLine)*(buffer.line_count-at-1));
  buffer.line_count -= 1;
}

static
void _BufLinePutAt(BufferLine &line, int at, int c)
{
  if (line.size % LINE_REALLOC_PERIOD == 0) {
    char *new_data = (char *)realloc(line.data, line.size+LINE_REALLOC_PERIOD+1);
    if (!new_data) return;
    line.data = new_data;
  }
  memmove(line.data+at+1, line.data+at, line.size-at);
  line.data[at] = c;
  line.data[++line.size] = 0;
}

static
void _BufLineWriteAt(BufferLine &line, int at, const char *s) 
{
  for (int i = 0; s[i]; i++) {
    _BufLinePutAt(line, at++, s[i]);
  }
  line.length = Utf8::LengthCStr(line.data);
}

static
auto _BufSanitizeCursor(const Buffer &buffer, BufferCurs cursor) -> BufferCurs
{
  if (cursor.line < 0) {
    cursor.line = 0;
  } else if (cursor.line >= buffer.line_count) {
    cursor.line = (int)(buffer.line_count-1);
    cursor.column = buffer.lines[cursor.line].size;
  }

  UZ ulen = Utf8::LengthCStr(buffer.lines[cursor.line].data);

  if (cursor.column < 0)
    cursor.column = 0;
  else if (cursor.column > ulen)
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
  const char *line = buffer.lines[cursor.line].data;
  const char *line_original = line;
  UZ max = buffer.lines[cursor.line].size;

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
  memmove(line.data+from, line.data+to, line.size-to);
  line.size -= to-from;
  line.data[line.size] = 0;
  line.length = Utf8::LengthCStr(line.data);
}

static
auto _BufInsert2(Buffer &buffer, BufferCurs cursor, const char *text, int alignment) -> BufferCurs 
{
  buffer.dirty = true;
  BufferCurs test_cursor = _BufSanitizeCursor(buffer, cursor);
  cursor = _BufUtifyCursor(buffer, test_cursor);
  while (*text) {
    char c = *text;
    if (c == '\r') {
      text++;
      continue;
    } else if (c == '\n') {
      text++;
      int pl = cursor.line;
      char *tail = buffer.lines[cursor.line].data+cursor.column;
      _BufInsertLine(buffer, ++cursor.line);
      _BufLineWriteAt(buffer.lines[cursor.line], 0, tail);
      buffer.lines[pl].data[cursor.column] = 0;
      buffer.lines[pl].size = cursor.column;
      buffer.lines[pl].length = Utf8::LengthCStr(buffer.lines[pl].data);
      cursor.column = 0;
    } else if (c == '\t') {
      text++;
      char s[] = { ' ', 0 };
      for (int j = 0; j < alignment; j++) {
        _BufLineWriteAt(buffer.lines[cursor.line], cursor.column++, s);
      }
    } else {
      const char *start = text;
      while (*text && *text != '\r' && *text != '\n' && *text != '\t') {
        text++;
      }
      size_t chunk_len = text - start;
      if (chunk_len > 0) {
        BufferLine &line = buffer.lines[cursor.line];
        size_t needed = line.size + chunk_len + LINE_REALLOC_PERIOD + 1;
        line.data = (char *)realloc(line.data, needed);
        memmove(line.data + cursor.column + chunk_len, line.data + cursor.column, line.size - cursor.column);
        memcpy(line.data + cursor.column, start, chunk_len);
        line.size += chunk_len;
        line.data[line.size] = 0;
        line.length = Utf8::LengthCStr(line.data);
        cursor.column += chunk_len;
      }
    }
  }
  
  return cursor;
}

static
auto _BufRangeLength(const Buffer &buffer, BufferRange range) -> UZ 
{
  if (range.from.line == range.to.line) {
    return range.to.column - range.from.column;
  } else {
    UZ length = buffer.lines[range.from.line].size-range.from.column+range.to.column;
    for (int i = range.from.line+1; i < range.to.line; i++) {
      length += buffer.lines[i].size;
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
  } else if (cursor.line < buffer.line_count-1 && cursor.column >= buffer.lines[cursor.line].length && hor > 0) {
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

auto Buffer::Remove(BufferRange range) -> BufferCurs 
{
  if (Buffer::CursorsEqual(range.from, range.to)) {
    range.from = Buffer::MoveCursor(range.from, -1, 0);
  }

  this->dirty = true;
  BufferRange return_range = SanitizeRange(range);
  range = _BufUtifyRange(*this, return_range);
  if (range.from.line == range.to.line) {
    _BufEraseFromLine(this->lines[range.from.line], range.from.column, range.to.column);
  } else {
    this->lines[range.from.line].data[range.from.column] = 0;
    this->lines[range.from.line].size = range.from.column;
    _BufLineWriteAt(this->lines[range.from.line], range.from.column, this->lines[range.to.line].data+range.to.column);
    this->lines[range.from.line].length = Utf8::LengthCStr(this->lines[range.from.line].data);

    int lines_to_remove = range.to.line - range.from.line;
    for (int i = range.from.line + 1; i <= range.to.line; ++i) {
      free(this->lines[i].data);
    }
    int remaining_lines_after = (int)this->line_count - (range.to.line + 1);
    if (remaining_lines_after > 0) {
      memmove(this->lines + range.from.line + 1,
              this->lines + range.to.line + 1,
              sizeof(BufferLine) * remaining_lines_after);
    }
    this->line_count -= lines_to_remove;
  }
  return return_range.from;
}

auto Buffer::Insert(BufferCurs cursor, std::string_view str) -> BufferCurs 
{
  if (str.empty()) return cursor;
  std::string copy{str};

  return _BufInsert2(*this, cursor, copy.c_str(), 8);
}

auto Buffer::GetRange(BufferRange range) const -> std::string
{
  std::string buf;

  int overline = _BufSwapRanges(range).to.line > this->line_count;
  range = _BufUtifyRange(*this, this->SanitizeRange(range));

  UZ range_len = _BufRangeLength(*this, range);
  UZ buf_len = range_len+(range.to.line-range.from.line)+2;
  buf.reserve(buf_len);

  if (range.from.line == range.to.line) {
    buf.append(this->lines[range.from.line].data+range.from.column, range_len);
  } else {
    buf.append(this->lines[range.from.line].data+range.from.column);
    buf += '\n';

    for (int i = range.from.line+1; i < range.to.line; ++i) {
      buf.append(this->lines[i].data, this->lines[i].size);
      buf += '\n';
    }

    buf.append(this->lines[range.to.line].data, range.to.column);
  }

  if (overline) 
    buf += '\n';

  return buf;
}

auto Buffer::GetChar(BufferCurs at) const -> int 
{
  if (at.line < 0)
    return 0;
  else if (at.line >= this->line_count)
    return 0;
  else if (at.column < 0)
    return 0;
  else if (at.column == this->lines[at.line].size)
  {
    // NOTE: We shouldn't report a newline on the last line.
    if (at.line == this->line_count-1)
      return 0;
    else
      return '\n';
  }
  else if (at.column > this->lines[at.line].size)
    return 0;
  at = _BufUtifyCursor(*this, at);
  UZ max = this->lines[at.line].size-at.column;
  const char *l = &this->lines[at.line].data[at.column];
  return Utf8::NextCStr(&l, &max);
}

auto Buffer::NextByteIter(BufferByteIter &iter) const -> void
{
  if (!iter.started) {
    iter.remaining_for_column = Utf8::GlyphLength(lines[iter.cursor.line].data);
  }

  iter.remaining_for_column--;
  if (iter.remaining_for_column == 0) {
    iter.cursor.column += 1;
    iter.remaining_for_column = Utf8::GlyphLength(lines[iter.cursor.line].data+iter.index_for_line);
  }

  if (iter.index_for_line < lines[iter.cursor.line].size) {
    iter.index_for_line += 1;
  } else {
    if (iter.cursor.line+1 < line_count) {
      iter.index_for_line = 0;
      iter.cursor.line++;
      iter.cursor.column = 0;
    }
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
  if (this->line_count == 0) {
    return {0, 0};
  }

  return {(I32)this->line_count-1, (I32)this->lines[this->line_count-1].size};
}

auto Buffer::GetPreRange(BufferCurs cursor) const -> BufferRange 
{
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
  result.from.column = this->lines[cursor.line].length;
  return result;
}

auto Buffer::GetLineRangeInside(I32 line) const -> BufferRange
{
  if (line < 0 || line >= this->line_count) {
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
  return this->line_count > 0;
}

auto Buffer::LineLength(int line) const -> int 
{
  if (line >= 0 && line < this->line_count)
    return (int)Utf8::LengthCStr(this->lines[line].data);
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
  _BufInsertLine(*this, 0);
}

Buffer::~Buffer()
{
  for (int i = 0; i < this->line_count; i += 1)
    free(this->lines[i].data);
  free(this->lines);
  this->lines = nullptr;
  this->line_count = 0;
  this->dirty = false; 
}

auto Buffer::CursorToByteOffset(BufferCurs cursor) const -> U64
{
  cursor = SanitizeCursor(cursor);
  U64 offset = 0;
  for (int i = 0; i < cursor.line && i < (int)line_count; i++) {
    offset += lines[i].size + 1; // line bytes plus '\n'
  }
  if (cursor.line >= 0 && cursor.line < (int)line_count) {
    BufferCurs utified = _BufUtifyCursor(*this, cursor);
    offset += utified.column;
  }
  return offset;
}

auto Buffer::ByteOffsetToCursor(U64 byte_offset) const -> BufferCurs
{
  if (line_count == 0) return {};

  U64 accumulated = 0;
  for (int i = 0; i < (int)line_count; i++) {
    U64 line_bytes = lines[i].size + 1; // +1 for '\n'
    if (accumulated + line_bytes > byte_offset || i == (int)line_count - 1) {
      U64 col_byte = byte_offset - accumulated;
      if (col_byte > lines[i].size) col_byte = lines[i].size;
      int rune_col = (int)Utf8::Length(std::string_view(lines[i].data, col_byte));
      return { i, rune_col };
    }
    accumulated += line_bytes;
  }
  // Past end
  int last = (int)line_count - 1;
  return { last, (int)lines[last].length };
}
