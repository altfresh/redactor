#pragma once

#include "Basics/Types.hpp"
#include <string_view>
#include <string>

struct BufferCurs
{
  int line;
  int column;

  constexpr auto operator<=>(const BufferCurs&) const = default;
};

struct BufferRange
{
  BufferCurs from;
  BufferCurs to;
};

struct CursorPair
{
  BufferCurs active;  // the moving end (like cursor_a)
  BufferCurs anchor;  // the selection anchor (like cursor_b)
};

struct BufferLine
{
  char *data;
  UZ size;
  // UTF8 Length
  UZ length;
};

struct BufferByteIter
{
  bool started;
  IZ remaining_for_column;
  IZ index_for_line;
  BufferCurs cursor;
};

struct Buffer
{
  bool dirty=false;
  struct BufferLine *lines=nullptr;
  UZ line_count=0;

  Buffer();
  ~Buffer();

  Buffer(const Buffer &other) = delete;
  Buffer(Buffer &&other)
  {
    if (&other != this) {
      this->dirty = other.dirty;
      other.dirty = false;
      this->lines = other.lines;
      other.lines = nullptr;
      this->line_count = other.line_count;
      other.line_count = 0;
    }
  }
  Buffer& operator=(Buffer&& other)
  {
    if (&other != this) {
      // Free existing lines before taking ownership of other's
      if (this->lines) {
        for (UZ i = 0; i < this->line_count; i++) {
          free(this->lines[i].data);
        }
        free(this->lines);
      }
      this->dirty = other.dirty;
      other.dirty = false;
      this->lines = other.lines;
      other.lines = nullptr;
      this->line_count = other.line_count;
      other.line_count = 0;
    }

    return *this;
  }

  auto SanitizeRange(BufferRange range) const -> BufferRange;
  auto SanitizeCursor(BufferCurs cursor) const -> BufferCurs;
  auto NormalizeRange(BufferRange range) const -> BufferRange;
  auto Remove(BufferRange range) -> BufferCurs;
  auto Insert(BufferCurs cursor, std::string_view str) -> BufferCurs;
  auto MoveCursor(BufferCurs cursor, I32 hor, I32 ver) const -> BufferCurs;
  auto TryMoveCursor(BufferCurs &cursor, I32 hor, I32 ver) const -> bool;
  auto GetRange(BufferRange range) const -> std::string;
  auto GetChar(BufferCurs at) const -> I32;
  auto LineLength(I32 line) const -> I32;
  auto CursorLineOffset(BufferCurs cursor) const -> I32;
  auto CursorToByteOffset(BufferCurs cursor) const -> U64;
  auto ByteOffsetToCursor(U64 byte_offset) const -> BufferCurs;
 
  auto NextByteIter(BufferByteIter &iter) const -> void;

  auto GetWholeRange() const -> BufferRange;
  auto GetEndCursor() const -> BufferCurs;
  auto GetPreRange(BufferCurs cursor) const -> BufferRange;
  auto GetPostRange(BufferCurs cursor) const -> BufferRange;
  auto GetLineRangeInside(I32 line) const -> BufferRange;
  auto GetLineRange(I32 line) const -> BufferRange;

  auto IsValid() const -> bool;
  auto CursorRemoveRange(BufferCurs cursor) const -> BufferRange;

  static
  auto CursorsEqual(BufferCurs a, BufferCurs b) -> bool;
  static
  auto RangeEmpty(BufferRange range) -> bool;
  /* no sanitzing done, might return wrong result if not sanitized */
  static
  auto CursorCmp(BufferCurs a, BufferCurs b) -> I32;
};
