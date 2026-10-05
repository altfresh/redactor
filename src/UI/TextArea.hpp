#pragma once

// A multi-line text box: wraps to its width, grows up to a number of lines
// and then scrolls. Enter is left to the owner (to send, say), Shift+Enter
// inserts a line break. Up on the first line and Down on the last are left to
// the owner too (prompt history).

#include "Basics/Types.hpp"
#include "UI/Builder.hpp"
#include <SDL3/SDL.h>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

struct TextAreaLine
{
  size_t start;
  size_t end;  // the line's text is [start, end)
  bool soft;   // wrapped: the next line continues it (end is not a '\n' or the end of the text)
};

struct TextArea
{
  static constexpr size_t NO_ANCHOR = (size_t)-1;

  std::string buf;
  size_t cursor = 0;          // byte offset
  size_t anchor = NO_ANCHOR;  // the other end of the selection
  bool focused = false;

  // Width of text in the box's font; set by Render, or by tests.
  std::function<F32(std::string_view)> measure;
  std::vector<TextAreaLine> lines; // as laid out by the last Layout()
  F32 line_height = 0;

  // Returns true if it used the event. Enter (without Shift), Escape, Tab,
  // and Up/Down past the first/last line are not used.
  bool HandleEvent(SDL_Event &event);

  // `scale` converts mouse positions (pixels) to layout units.
  void Render(UiBuilder &ui, const char *id, const char *placeholder, F32 width, int max_lines, F32 scale);

  // Editing, also used by HandleEvent.
  void SetText(std::string_view text);
  void Insert(std::string_view text);
  void Backspace(bool word);
  void Delete(bool word);
  void MoveLeft(bool word, bool select);
  void MoveRight(bool word, bool select);
  // Returns false (and does nothing) on the first/last line.
  bool MoveVertical(int dir, bool select);
  void MoveLineStart(bool select);
  void MoveLineEnd(bool select);
  void SelectAll();
  bool HasSelection() const { return anchor != NO_ANCHOR && anchor != cursor; }
  std::string SelectedText() const;
  void DeleteSelection();

  // Wraps buf into lines at most `width` wide (needs measure).
  void Layout(F32 width);
  size_t LineOf(size_t offset) const;
  // The offset in `line` closest to x.
  size_t OffsetAt(size_t line, F32 x) const;

private:
  F32 wrap_width = 0;
  F32 area_width = 0;   // the text column's width last frame (layout units); wraps to it once known
  std::string laid_out; // buf as of the last Layout, to skip it when nothing changed
  F32 preferred_x = -1; // kept across Up/Down so the cursor doesn't drift left

  void Select(bool select);
  size_t LineEndLimit(size_t line) const;
};
