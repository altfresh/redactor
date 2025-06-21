#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include "Basics/Utf8.hpp"
#include "Buffer.hpp"

#define LINE_REALLOC_PERIOD 1024
#define LINES_REALLOC_PERIOD 32

static void AddLine(Buffer &buffer)
{
  if (buffer.line_count % LINES_REALLOC_PERIOD == 0)
    buffer.lines = (BufferLine *)realloc(buffer.lines, sizeof(BufferLine)*(buffer.line_count+LINES_REALLOC_PERIOD));
  buffer.line_count += 1;
}

static void InsertLine(Buffer &buffer, int at)
{
  AddLine(buffer);
  memmove(buffer.lines+at+1, buffer.lines+at, sizeof(BufferLine)*(buffer.line_count-at-1));
  buffer.lines[at].data = (char *)calloc(1, LINE_REALLOC_PERIOD+1 /* plus sentinel */);
  buffer.lines[at].length = 0;
  buffer.lines[at].size = 0;
}

static void RemoveLine(Buffer &buffer, int at)
{
  free(buffer.lines[at].data);
  memmove(buffer.lines+at, buffer.lines+at+1, sizeof(BufferLine)*(buffer.line_count-at-1));
  buffer.line_count -= 1;
}

static void LinePutAt(BufferLine &line, int at, int c)
{
  if (line.size % LINE_REALLOC_PERIOD == 0)
    line.data = (char *)realloc(line.data, line.size+LINE_REALLOC_PERIOD+1);
  memmove(line.data+at+1, line.data+at, line.size-at);
  line.data[at] = c;
  line.data[++line.size] = 0;
}

static void LineWriteAt(BufferLine &line, int at, const char *s) 
{
  for (int i = 0; s[i]; i++) {
    LinePutAt(line, at++, s[i]);
  }
  line.length = Utf8::LengthCStr(line.data);
}

static auto SanitizeCursor(Buffer &buffer, BufferCurs cursor) -> BufferCurs
{
  if (cursor.line < 0)
    cursor.line = 0;
  else if (cursor.line >= buffer.line_count)
    cursor.line = (int)(buffer.line_count-1);

  UZ ulen = Utf8::LengthCStr(buffer.lines[cursor.line].data);

  if (cursor.column < 0)
    cursor.column = 0;
  else if (cursor.column > ulen)
    cursor.column = (int)ulen;
  return cursor;
}

static auto SwapRanges(BufferRange range) -> BufferRange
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

static auto SanitizeRange(Buffer &buffer, BufferRange range) -> BufferRange 
{
  range.from = SanitizeCursor(buffer, range.from);
  range.to = SanitizeCursor(buffer, range.to);
  
  range = SwapRanges(range);
  return range;
}

static auto UtifyCursor(Buffer &buffer, BufferCurs cursor) -> BufferCurs 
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
static auto UtifyRange(Buffer &buffer, BufferRange range) -> BufferRange 
{
  range.from = UtifyCursor(buffer, range.from);
  range.to   = UtifyCursor(buffer, range.to);
  return range;
}

static void EraseFromLine(BufferLine &line, int from, int to)
{
  memmove(line.data+from, line.data+to, line.size-to);
  line.size -= to-from;
  line.data[line.size] = 0;
  line.length = Utf8::LengthCStr(line.data);
}

static auto BufferInsert2(Buffer &buffer, BufferCurs cursor, const char *text, int alignment) -> BufferCurs 
{
  buffer.dirty = true;
  BufferCurs test_cursor = SanitizeCursor(buffer, cursor);
  cursor = UtifyCursor(buffer, test_cursor);
  UZ sl = Utf8::LengthCStr(text);
  char c;
  while ((c = *text++)) {
    if (c == '\r') {
      // Temporary?
      sl -= 1;
    } else if (c == '\n') {
      int pl = cursor.line;
      char *tail = buffer.lines[cursor.line].data+cursor.column;
      InsertLine(buffer, ++cursor.line);
      LineWriteAt(buffer.lines[cursor.line], 0, tail);
      buffer.lines[pl].data[cursor.column] = 0;
      buffer.lines[pl].size = cursor.column;
      buffer.lines[pl].length = Utf8::LengthCStr(buffer.lines[pl].data);
      cursor.column = 0;
      sl = Utf8::LengthCStr(text);
    } else if (c == '\t') {
      char s[] = { ' ', 0 };
      for (int j = 0; j < alignment; j++) {
        LineWriteAt(buffer.lines[cursor.line], cursor.column++, s);
      }
    } else {
      char s[] = {c, 0};
      LineWriteAt(buffer.lines[cursor.line], cursor.column++, s);
    }
  }
  
  return cursor;
}

static auto RangeLength(Buffer &buffer, BufferRange range) -> UZ 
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

static auto BufferMoveCursor_(Buffer &buffer, BufferCurs cursor, I32 hor, I32 ver) -> BufferCurs 
{
  cursor = SanitizeCursor(buffer, cursor);
  if (cursor.column == 0 && hor < 0 && cursor.line > 0) {
    cursor.line--;
    cursor.column = (int)buffer.lines[cursor.line].length;
    return BufferMoveCursor_(buffer, cursor, hor+1, 0);
  } else if (cursor.line < buffer.line_count-1 && cursor.column >= buffer.lines[cursor.line].length && hor > 0) {
    cursor.line++;
    cursor.column = 0;
    return BufferMoveCursor_(buffer, cursor, hor-1, 0);
  } else {
    cursor.column += hor;
    cursor.line += ver;
    return SanitizeCursor(buffer, cursor);
  }
}

auto Buffer::SanitizeRange(BufferRange range) -> BufferRange 
{
  return ::SanitizeRange(*this, range);
}

auto Buffer::SanitizeCursor(BufferCurs cursor) -> BufferCurs 
{
  return ::SanitizeCursor(*this, cursor);
}

auto Buffer::NormalizeRange(BufferRange range)  -> BufferRange 
{
  return SwapRanges(range);
}

bool Buffer::CursorsEqual(BufferCurs a, BufferCurs b)
{
  return a.line == b.line && a.column == b.column;
}

bool Buffer::RangeEmpty(BufferRange range)
{
  return Buffer::CursorsEqual(range.from, range.to);
}

auto Buffer::Remove(BufferRange range) -> BufferCurs 
{
  if (Buffer::CursorsEqual(range.from, range.to)) {
    range.from = Buffer::MoveCursor(range.from, -1, 0);
  }

  this->dirty = true;
  BufferRange return_range = SanitizeRange(range);
  range = UtifyRange(*this, return_range);
  if (range.from.line == range.to.line) {
    EraseFromLine(this->lines[range.from.line], range.from.column, range.to.column);
  } else {
    this->lines[range.from.line].data[range.from.column] = 0;
    this->lines[range.from.line].size = range.from.column;
    LineWriteAt(this->lines[range.from.line], range.from.column, this->lines[range.to.line].data+range.to.column);
    this->lines[range.from.line].length = Utf8::LengthCStr(this->lines[range.from.line].data);

    for (int i = range.from.line+1; i <= range.to.line; ++i) {
      RemoveLine(*this, range.from.line+1);
    }
  }
  return return_range.from;
}

// FIXME: SLOW!
auto Buffer::Insert(BufferCurs cursor, Str str) -> BufferCurs 
{
  char *copy = (char*)malloc(str.size+1);
  memcpy(copy, str.data, str.size);
  copy[str.size] = 0;

  return BufferInsert2(*this, cursor, copy, 8);
}

// FIXME: This function is atrocious
auto Buffer::GetRange(BufferRange range) -> Str 
{
  int overline = SwapRanges(range).to.line > this->line_count;
  range = UtifyRange(*this, this->SanitizeRange(range));

  UZ range_len = RangeLength(*this, range);
  UZ buf_len = range_len+(range.to.line-range.from.line)+2;
  char *buf = (char *)malloc(buf_len);
  *buf = 0;
  char *cur = buf;
  
  if (range.from.line == range.to.line) {
    cur = strncat(buf, this->lines[range.from.line].data+range.from.column, range_len);
  } else {
    cur = strcat(cur, this->lines[range.from.line].data+range.from.column);
    cur = strcat(cur, "\n");

    for (int i = range.from.line+1; i < range.to.line; ++i) {
      cur = strcat(cur, this->lines[i].data);
      cur = strcat(cur, "\n");
    }
    cur = strncat(cur, this->lines[range.to.line].data, range.to.column);
  }
  if (overline) 
    buf[buf_len-2] = '\n'; 
  buf[buf_len-1] = 0; 
  return {(U8*)buf, strlen(buf)};
}

auto Buffer::GetChar(BufferCurs at) -> int 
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
  at = UtifyCursor(*this, at);
  UZ max = this->lines[at.line].size-at.column;
  const char *l = &this->lines[at.line].data[at.column];
  return Utf8::NextCStr(&l, &max);
}

auto Buffer::Create() -> Buffer 
{
  Buffer buffer = { 0 };
  InsertLine(buffer, 0);
  return buffer;
}

auto Buffer::MoveCursor(BufferCurs cursor, I32 hor, I32 ver)  -> BufferCurs 
{
  return BufferMoveCursor_(*this, cursor, hor, ver);
}

auto Buffer::GetWholeRange() -> BufferRange
{
  return {{}, GetEndCursor()};
}

auto Buffer::GetEndCursor() -> BufferCurs
{
  // like that would ever happen :)
  assert(this->line_count > 0);

  return {(I32)this->line_count-1, (I32)this->lines[this->line_count-1].size};
}

auto Buffer::GetPreRange(BufferCurs cursor) -> BufferRange 
{
  BufferRange result = {};
  result.from = cursor;
  result.to = cursor;
  result.from.column = 0;
  return result;
}

auto Buffer::GetPostRange(BufferCurs cursor) -> BufferRange 
{
  cursor = SanitizeCursor(cursor);

  BufferRange result = {};
  result.from = cursor;
  result.to = cursor;
  result.from.column = this->lines[cursor.line].length;
  return result;
}

auto Buffer::GetLineRange(I32 line) -> BufferRange
{
  BufferRange result = {};
  if (line == line_count-1) {
    result.from.line = line-1; 
    result.from.column = 100000; 
    result.to.line = line; 
    result.to.column = 100000;
  } else {
    result.from.line = line; 
    result.to.line = line+1; 
  }
  return SanitizeRange(result);
}

bool Buffer::TryMoveCursor(BufferCurs &cursor, int hor, int ver)
{
  BufferCurs prev_cursor = cursor;
  cursor = BufferMoveCursor_(*this, cursor, hor, ver);
  return !Buffer::CursorsEqual(prev_cursor, cursor);
}

bool Buffer::IsValid()
{
  return this->line_count > 0;
}

void Buffer::Destroy()
{
  for (int i = 0; i < this->line_count; i += 1)
    free(this->lines[i].data);
  free(this->lines);
}

auto Buffer::LineLength(int line) -> int 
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

auto Buffer::CursorRemoveRange(BufferCurs cursor) -> BufferRange
{
  return {BufferMoveCursor_(*this, cursor, -1, 0), cursor};
}
