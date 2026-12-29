#pragma once

// A standards-shaped text interface (flat character-offset model) over the
// editor's Buffer. Kept independent of Editor so it is unit-testable with just a
// Buffer and a caret source.

#include "A11y/A11y.hpp"
#include "TextEngine/Buffer.hpp"

// Where the caret/selection live and how to move them. The editor implements
// this over cursor_a/cursor_b; tests use a trivial in-memory version.
struct AccCaretSource
{
  virtual ~AccCaretSource() {}
  virtual BufferCurs Caret() const = 0;
  virtual BufferCurs Anchor() const = 0;                 // selection anchor
  virtual bool SetCaret(BufferCurs c) { (void)c; return false; }
  virtual bool SetSelection(BufferCurs anchor, BufferCurs active)
  {
    (void)anchor; (void)active; return false;
  }
};

// A simple caret source for tests and read-only cases.
struct AccPlainCaret : AccCaretSource
{
  BufferCurs caret{0, 0};
  BufferCurs anchor{0, 0};
  BufferCurs Caret() const override { return caret; }
  BufferCurs Anchor() const override { return anchor; }
  bool SetCaret(BufferCurs c) override { caret = c; anchor = c; return true; }
  bool SetSelection(BufferCurs a, BufferCurs b) override { anchor = a; caret = b; return true; }
};

struct AccText : AccTextProvider
{
  const Buffer *buf;
  AccCaretSource *caret;

  AccText(const Buffer *b, AccCaretSource *c) : buf(b), caret(c) {}

  // --- offset <-> (line, column) in the flat "lines joined by '\n'" model ---
  I64 OffsetOf(BufferCurs c) const;
  BufferCurs CursorAt(I64 offset) const;

  I64  CharacterCount() const override;
  std::string GetText(I64 start, I64 end) const override;
  I64  CaretOffset() const override;
  bool SetCaretOffset(I64 offset) override;
  void GetSelection(I64 *start, I64 *end) const override;
  bool SetSelection(I64 start, I64 end) override;
  I64  LineCount() const override;
  I64  LineAtOffset(I64 offset) const override;
  I64  OffsetAtLine(I64 line) const override;
  void LineRange(I64 line, I64 *start, I64 *end) const override;
  void RangeAtOffset(I64 offset, Granularity g, I64 *start, I64 *end) const override;

private:
  // Cache of each line's starting flat offset, rebuilt when the buffer's
  // revision changes. prefix[i] = flat offset of line i's first character.
  mutable std::vector<I64> prefix_;
  mutable U64 prefix_rev_ = ~0ull;
  void EnsurePrefix() const;
};
