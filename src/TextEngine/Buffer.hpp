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

#include <vector>

struct BufferLine
{
  std::string data;
  // UTF8 Length
  UZ length = 0;

  // Cached pixel width of `data`, tabs expanded, in one font at one size and
  // tab width, for the editor's widest-line scan (see MaxLineWidthCache).
  // Buffer resets `width` to -1 whenever it changes the line, so an edit
  // re-measures only the lines it touched.
  F32 width = -1;
  const void *width_font = nullptr;
  F32 width_font_size = 0;
  I32 width_tab_width = 0;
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
  std::vector<BufferLine> lines;

  // Identifies the buffer's current text. Every Insert/Remove (and construction)
  // gives it a value never used before by any buffer, so it can key caches of
  // things derived from the text without comparing the text itself.
  U64 revision;
  // Lines at the start and at the end that no Insert or Remove has touched
  // since MarkUnchanged(); whatever changed lies between them. A new buffer
  // counts as entirely changed. CsvIndex uses it to re-scan only edits.
  I32 unchanged_prefix = 0;
  I32 unchanged_suffix = 0;
  auto MarkUnchanged() -> void;

  Buffer();
  ~Buffer();

  Buffer(const Buffer &other) = delete;
  Buffer(Buffer &&other) = default;
  Buffer& operator=(Buffer&& other) = default;

  auto SanitizeRange(BufferRange range) const -> BufferRange;
  auto SanitizeCursor(BufferCurs cursor) const -> BufferCurs;
  auto NormalizeRange(BufferRange range) const -> BufferRange;
  auto Remove(BufferRange range) -> BufferCurs;
  auto Insert(BufferCurs cursor, std::string_view str) -> BufferCurs;
  auto MoveCursor(BufferCurs cursor, I32 hor, I32 ver) const -> BufferCurs;
  auto TryMoveCursor(BufferCurs &cursor, I32 hor, I32 ver) const -> bool;
  auto GetRange(BufferRange range) const -> std::string;
  // Columns from..to (characters) of `line`, as GetRange gives them, but
  // viewed in place: valid until the buffer changes.
  auto GetLineText(I32 line, I32 from, I32 to) const -> std::string_view;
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
