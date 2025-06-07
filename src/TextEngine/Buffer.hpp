#ifndef RED_BUFFER_H
#define RED_BUFFER_H

#include "Basics/Defines.hpp"

struct BufferCurs
{
  int line;
  int column;
};

struct BufferRange
{
  BufferCurs from;
  BufferCurs to;
};

struct BufferLine
{
  char *data;
  UZ size;
  // UTF8 Length
  UZ length;
};

struct Buffer
{
  bool dirty;
  struct BufferLine *lines;
  UZ line_count;

  static auto Create() -> Buffer;
  void Destroy();

  auto SanitizeRange(BufferRange range) -> BufferRange;
  auto SanitizeCursor(BufferCurs cursor) -> BufferCurs;
  auto NormalizeRange(BufferRange range) -> BufferRange;
  auto Remove(BufferRange range) -> BufferCurs;
  auto Insert(BufferCurs cursor, Str str) -> BufferCurs;
  auto MoveCursor(BufferCurs cursor, I32 hor, I32 ver) -> BufferCurs;
  auto TryMoveCursor(BufferCurs &cursor, I32 hor, I32 ver) -> bool;
  auto GetRange(BufferRange range) -> Str;
  auto GetChar(BufferCurs at) -> I32;
  auto LineLength(I32 line) -> I32;
  auto CursorLineOffset(BufferCurs cursor) -> I32;

  auto GetWholeRange() -> BufferRange;
  auto GetEndCursor() -> BufferCurs;
  auto GetPreRange(BufferCurs Cursor) -> BufferRange;
  auto GetPostRange(BufferCurs Cursor) -> BufferRange;
  auto GetLineRange(I32 Line) -> BufferRange;

  auto IsValid() -> bool;

  static auto CursorsEqual(BufferCurs a, BufferCurs b) -> bool;
  static auto RangeEmpty(BufferRange range) -> bool;
  // no sanitzing done, might return wrong result if not sanitized
  static auto CursorCmp(BufferCurs a, BufferCurs b) -> I32;
};

static inline constexpr BufferRange BufferRangeFromCursor(BufferCurs cursor)
{
  return { cursor, cursor };
}

#endif
