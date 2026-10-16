#include "TextArea.hpp"
#include "Basics/Clipboard.hpp"
#include "Basics/Math.hpp"
#include "Gfx/ResourcePack.hpp"
#include "SDL3_ttf/SDL_ttf.h"

static constexpr Rgba TEXTAREA_TEXT        = 0xFFFFFFFF;
static constexpr Rgba TEXTAREA_PLACEHOLDER = 0x888888FF;
static constexpr Rgba TEXTAREA_SELECTION   = 0x6688CCAA;
static constexpr Rgba TEXTAREA_CURSOR      = 0xAAAAAAFF;
static constexpr F32  TEXTAREA_PADDING_X   = 8;
static constexpr F32  TEXTAREA_PADDING_Y   = 4;

static bool _IsContinuation(char c)
{
  return ((U8)c & 0xC0) == 0x80;
}

static size_t _PrevChar(std::string_view text, size_t at)
{
  if (at == 0) return 0;
  at--;
  while (at > 0 && _IsContinuation(text[at])) at--;
  return at;
}

static size_t _NextChar(std::string_view text, size_t at)
{
  if (at >= text.size()) return text.size();
  at++;
  while (at < text.size() && _IsContinuation(text[at])) at++;
  return at;
}

static bool _IsWordChar(char c)
{
  return (U8)c >= 0x80 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// Ctrl+Left: back over spaces, then over a word (or a run of punctuation).
static size_t _PrevWord(std::string_view text, size_t at)
{
  while (at > 0 && (text[at - 1] == ' ' || text[at - 1] == '\n' || text[at - 1] == '\t')) at--;
  if (at == 0) return 0;
  bool word = _IsWordChar(text[at - 1]);
  while (at > 0 && text[at - 1] != ' ' && text[at - 1] != '\n' && _IsWordChar(text[at - 1]) == word) at--;
  return at;
}

static size_t _NextWord(std::string_view text, size_t at)
{
  while (at < text.size() && (text[at] == ' ' || text[at] == '\n' || text[at] == '\t')) at++;
  if (at >= text.size()) return text.size();
  bool word = _IsWordChar(text[at]);
  while (at < text.size() && text[at] != ' ' && text[at] != '\n' && _IsWordChar(text[at]) == word) at++;
  return at;
}

void TextArea::Select(bool select)
{
  if (select) {
    if (this->anchor == NO_ANCHOR) this->anchor = this->cursor;
  } else {
    this->anchor = NO_ANCHOR;
  }
}

void TextArea::SetText(std::string_view text)
{
  this->buf = text;
  this->cursor = this->buf.size();
  this->anchor = NO_ANCHOR;
  this->preferred_x = -1;
}

std::string TextArea::SelectedText() const
{
  if (!this->HasSelection()) return "";
  size_t a = Math::Min(this->anchor, this->cursor), b = Math::Max(this->anchor, this->cursor);
  return this->buf.substr(a, b - a);
}

void TextArea::DeleteSelection()
{
  if (!this->HasSelection()) {
    this->anchor = NO_ANCHOR;
    return;
  }
  size_t a = Math::Min(this->anchor, this->cursor), b = Math::Max(this->anchor, this->cursor);
  this->buf.erase(a, b - a);
  this->cursor = a;
  this->anchor = NO_ANCHOR;
}

void TextArea::Insert(std::string_view text)
{
  this->DeleteSelection();
  std::string clean;
  clean.reserve(text.size());
  for (char c : text) {
    if (c != '\r') clean += c; // pasted CRLF text
  }
  this->buf.insert(this->cursor, clean);
  this->cursor += clean.size();
  this->preferred_x = -1;
}

void TextArea::Backspace(bool word)
{
  this->preferred_x = -1;
  if (this->HasSelection()) {
    this->DeleteSelection();
    return;
  }
  this->anchor = NO_ANCHOR;
  size_t from = word ? _PrevWord(this->buf, this->cursor) : _PrevChar(this->buf, this->cursor);
  this->buf.erase(from, this->cursor - from);
  this->cursor = from;
}

void TextArea::Delete(bool word)
{
  this->preferred_x = -1;
  if (this->HasSelection()) {
    this->DeleteSelection();
    return;
  }
  this->anchor = NO_ANCHOR;
  size_t to = word ? _NextWord(this->buf, this->cursor) : _NextChar(this->buf, this->cursor);
  this->buf.erase(this->cursor, to - this->cursor);
}

void TextArea::MoveLeft(bool word, bool select)
{
  this->preferred_x = -1;
  if (!select && this->HasSelection()) {
    this->cursor = Math::Min(this->anchor, this->cursor);
    this->anchor = NO_ANCHOR;
    return;
  }
  this->Select(select);
  this->cursor = word ? _PrevWord(this->buf, this->cursor) : _PrevChar(this->buf, this->cursor);
}

void TextArea::MoveRight(bool word, bool select)
{
  this->preferred_x = -1;
  if (!select && this->HasSelection()) {
    this->cursor = Math::Max(this->anchor, this->cursor);
    this->anchor = NO_ANCHOR;
    return;
  }
  this->Select(select);
  this->cursor = word ? _NextWord(this->buf, this->cursor) : _NextChar(this->buf, this->cursor);
}

void TextArea::SelectAll()
{
  this->anchor = 0;
  this->cursor = this->buf.size();
}

void TextArea::Layout(F32 width)
{
  if (!this->lines.empty() && this->laid_out == this->buf && this->wrap_width == width) return;
  this->laid_out = this->buf;
  this->wrap_width = width;
  this->lines.clear();

  std::string_view text = this->buf;
  size_t start = 0;
  for (;;) {
    size_t hard_end = text.find('\n', start);
    if (hard_end == std::string_view::npos) hard_end = text.size();

    size_t pos = start;
    do {
      size_t end = hard_end;
      if (this->measure && pos < hard_end && this->measure(text.substr(pos, hard_end - pos)) > width) {
        // The longest run of whole characters from pos that fits, by binary
        // search over where each character ends.
        std::vector<size_t> ends;
        for (size_t at = _NextChar(text, pos); at <= hard_end; at = _NextChar(text, at)) {
          ends.push_back(at);
          if (at == hard_end) break;
        }
        size_t lo = 0, hi = ends.size(); // ends[0..lo) fit
        while (lo < hi) {
          size_t mid = (lo + hi) / 2;
          if (this->measure(text.substr(pos, ends[mid] - pos)) <= width) lo = mid + 1;
          else hi = mid;
        }
        end = lo > 0 ? ends[lo - 1] : ends[0]; // at least one character
        // Break after the last space that fits, if there is one.
        size_t space = text.substr(pos, end - pos).rfind(' ');
        if (space != std::string_view::npos && space > 0) end = pos + space + 1;
      }
      this->lines.push_back({pos, end, end < hard_end});
      pos = end;
    } while (pos < hard_end);

    if (hard_end >= text.size()) break;
    start = hard_end + 1;
  }
}

size_t TextArea::LineOf(size_t offset) const
{
  size_t line = 0;
  for (size_t i = 0; i < this->lines.size(); i++) {
    if (this->lines[i].start <= offset) line = i;
    else break;
  }
  return line;
}

// The last offset the cursor can sit at on `line`: before the next line's
// first character on a wrapped line, at the '\n' (or the end) otherwise.
size_t TextArea::LineEndLimit(size_t line) const
{
  const TextAreaLine &l = this->lines[line];
  return l.soft ? _PrevChar(this->buf, l.end) : l.end;
}

size_t TextArea::OffsetAt(size_t line, F32 x) const
{
  if (line >= this->lines.size()) return this->buf.size();
  const TextAreaLine &l = this->lines[line];
  size_t limit = this->LineEndLimit(line);
  size_t best = l.start;
  F32 best_dist = x < 0 ? 0 : x;
  for (size_t at = l.start; at < limit;) {
    at = _NextChar(this->buf, at);
    F32 w = this->measure ? this->measure(std::string_view(this->buf).substr(l.start, at - l.start)) : 0;
    F32 dist = w > x ? w - x : x - w;
    if (dist < best_dist) {
      best_dist = dist;
      best = at;
    }
    if (w > x) break;
  }
  return best;
}

bool TextArea::MoveVertical(int dir, bool select)
{
  if (this->lines.empty()) return false;
  size_t line = this->LineOf(this->cursor);
  if ((dir < 0 && line == 0) || (dir > 0 && line + 1 >= this->lines.size())) return false;
  if (this->preferred_x < 0) {
    const TextAreaLine &l = this->lines[line];
    this->preferred_x = this->measure ? this->measure(std::string_view(this->buf).substr(l.start, this->cursor - l.start)) : 0;
  }
  F32 x = this->preferred_x;
  this->Select(select);
  this->cursor = this->OffsetAt(dir < 0 ? line - 1 : line + 1, x);
  this->preferred_x = x;
  return true;
}

void TextArea::MoveLineStart(bool select)
{
  this->preferred_x = -1;
  this->Select(select);
  if (!this->lines.empty()) this->cursor = this->lines[this->LineOf(this->cursor)].start;
}

void TextArea::MoveLineEnd(bool select)
{
  this->preferred_x = -1;
  this->Select(select);
  if (!this->lines.empty()) this->cursor = this->LineEndLimit(this->LineOf(this->cursor));
}

bool TextArea::HandleEvent(SDL_Event &event)
{
  if (!this->focused) return false;

  if (event.type == SDL_EVENT_TEXT_INPUT) {
    this->Insert(event.text.text);
    return true;
  }
  if (event.type != SDL_EVENT_KEY_DOWN) return false;

  // The modifiers held when the key was pressed: by the time the event is
  // handled they may have been released (a quick Shift+Enter).
  SDL_Keymod mods = event.key.mod;
  bool shift = (mods & SDL_KMOD_SHIFT) != 0;
  bool ctrl = (mods & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
  SDL_Keycode key = event.key.key;

  if (ctrl) {
    switch (key) {
    case SDLK_A: this->SelectAll(); return true;
    case SDLK_C:
    case SDLK_X:
      if (this->HasSelection()) {
        SDL_SetClipboardText(this->SelectedText().c_str());
        if (key == SDLK_X) this->DeleteSelection();
      }
      return true;
    case SDLK_V: {
      std::string clip = Clipboard::GetText();
      if (!clip.empty()) {
        this->Insert(clip);
      }
      return true;
    }
    default:
      break;
    }
  }

  switch (key) {
  case SDLK_RETURN:
  case SDLK_KP_ENTER:
    if (!shift) return false;
    this->Insert("\n");
    return true;
  case SDLK_LEFT: this->MoveLeft(ctrl, shift); return true;
  case SDLK_RIGHT: this->MoveRight(ctrl, shift); return true;
  case SDLK_UP:
    if (this->MoveVertical(-1, shift)) return true;
    if (!shift) return false; // past the first line: the owner's (history)
    this->Select(true);
    this->cursor = 0;
    return true;
  case SDLK_DOWN:
    if (this->MoveVertical(1, shift)) return true;
    if (!shift) return false;
    this->Select(true);
    this->cursor = this->buf.size();
    return true;
  case SDLK_HOME:
    if (ctrl) {
      this->Select(shift);
      this->cursor = 0;
    } else {
      this->MoveLineStart(shift);
    }
    return true;
  case SDLK_END:
    if (ctrl) {
      this->Select(shift);
      this->cursor = this->buf.size();
    } else {
      this->MoveLineEnd(shift);
    }
    return true;
  case SDLK_BACKSPACE: this->Backspace(ctrl); return true;
  case SDLK_DELETE: this->Delete(ctrl); return true;
  default:
    return false;
  }
}

void TextArea::Render(UiBuilder &ui, const char *id, const char *placeholder, F32 width, int max_lines, F32 scale)
{
  ResourcePack *res = ui.res;
  this->measure = [res](std::string_view text) -> F32 {
    TTF_Font *font = res->GetFont("font.ui");
    if (!font || text.empty()) return 0;
    int w = 0;
    TTF_MeasureString(font, text.data(), text.size(), 0, &w, nullptr);
    return (F32)w;
  };
  if (TTF_Font *font = res->GetFont("font.ui")) this->line_height = (F32)TTF_GetFontHeight(font);
  if (this->cursor > this->buf.size()) this->cursor = this->buf.size();
  if (this->anchor != NO_ANCHOR && this->anchor > this->buf.size()) this->anchor = NO_ANCHOR;

  F32 text_width = this->area_width > 0 ? this->area_width : width - TEXTAREA_PADDING_X * 2;
  this->Layout(Math::Max(text_width, 20.0f));

  ui.BeginRow();
    ui.SetID(id);
    ui.SetInteractive(true);
    ui.SetDims(ui.DimProp(1), ui.DimAuto());
    ui.SetPadding(TEXTAREA_PADDING_X, TEXTAREA_PADDING_Y);
    ui.SetColor(this->focused ? 0x555555FF : (ui.IsHovered() ? 0x4A4A4AFF : 0x3A3A3AFF));
    ui.SetBorder(this->focused ? 0x6688CCFF : 0x444444FF);
    bool clicked = ui.IsClicked();
    bool pressed = ui.IsPressed();
    int clicks = ui.GetClicks();

    size_t visible = Math::Min(Math::Max(this->lines.size(), (size_t)1), (size_t)Math::Max(max_lines, 1));
    ui.BeginColumn();
      ui.SetID("text");
      ui.SetInteractive(false); // clicks belong to the box
      ui.SetDims(ui.DimProp(1), ui.DimPx(visible * this->line_height));
      ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
      FocusElement *area = ui.focus->Get(ui.current->hash);
      if (area && scale > 0 && area->rect.w > 0) this->area_width = area->rect.w / scale;

      // Mouse: place the cursor, drag to select, double-click a word,
      // triple-click everything. Positions are in pixels; text in layout units.
      if ((clicked || pressed) && area && scale > 0) {
        this->focused = true;
        F32 local_x = (ui.focus->mouse_x - area->rect.x) / scale;
        F32 local_y = (ui.focus->mouse_y - area->rect.y) / scale - area->scroll.y;
        size_t line = this->line_height > 0 ? (size_t)Math::Max(local_y / this->line_height, 0.0f) : 0;
        line = Math::Min(line, this->lines.size() - 1);
        size_t at = this->OffsetAt(line, local_x);
        if (clicked && clicks == 2) {
          size_t a = at, b = at;
          while (a > 0 && _IsWordChar(this->buf[a - 1])) a--;
          while (b < this->buf.size() && _IsWordChar(this->buf[b])) b++;
          this->anchor = a;
          this->cursor = b;
        } else if (clicked && clicks >= 3) {
          this->SelectAll();
        } else if (clicked) {
          this->anchor = NO_ANCHOR;
          this->cursor = at;
        } else {
          if (this->anchor == NO_ANCHOR) this->anchor = this->cursor;
          this->cursor = at;
        }
        this->preferred_x = -1;
      }

      // Keep the cursor's line in view.
      size_t cursor_line = this->LineOf(this->cursor);
      if (this->focused && area && this->line_height > 0) {
        F32 view_h = visible * this->line_height;
        F32 top = cursor_line * this->line_height;
        if (-area->scroll.y > top) area->scroll.y = -top;
        else if (-area->scroll.y + view_h < top + this->line_height) area->scroll.y = -(top + this->line_height - view_h);
      }

      size_t sel_a = this->HasSelection() ? Math::Min(this->anchor, this->cursor) : NO_ANCHOR;
      size_t sel_b = this->HasSelection() ? Math::Max(this->anchor, this->cursor) : NO_ANCHOR;
      bool show_placeholder = this->buf.empty();

      for (size_t i = 0; i < this->lines.size(); i++) {
        const TextAreaLine &line = this->lines[i];
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1), ui.DimPx(this->line_height));
          auto put = [&](size_t a, size_t b, bool selected) {
            if (a >= b) return;
            std::string_view text = std::string_view(this->buf).substr(a, b - a);
            if (selected) {
              ui.BeginRow();
                ui.SetColor(TEXTAREA_SELECTION);
                ui.MediaText("font.ui", text, TEXTAREA_TEXT);
              ui.End();
            } else {
              ui.MediaText("font.ui", text, TEXTAREA_TEXT);
            }
          };
          auto put_cursor = [&]() {
            ui.BeginColumn();
              ui.SetDims(ui.DimPx(2), ui.DimPx(this->line_height));
              ui.SetColor(TEXTAREA_CURSOR);
            ui.End();
          };

          bool cursor_here = this->focused && !this->HasSelection() && i == cursor_line;
          size_t end = line.end;
          if (cursor_here) {
            put(line.start, this->cursor, false);
            put_cursor();
            put(this->cursor, end, false);
          } else if (sel_a != NO_ANCHOR) {
            size_t a = Math::Clamp(sel_a, line.start, end), b = Math::Clamp(sel_b, line.start, end);
            put(line.start, a, false);
            put(a, b, true);
            put(b, end, false);
          } else {
            put(line.start, end, false);
          }
          if (show_placeholder && i == 0) ui.MediaText("font.ui", placeholder, TEXTAREA_PLACEHOLDER);
        ui.End();
      }
    ui.End();
  ui.End();
}
