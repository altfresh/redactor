#include "TextInput.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Basics/Clipboard.hpp"
#include "Basics/Utf8.hpp"
#include <cstring>
#include <algorithm>

// Glyph boundaries (Utf8's rule: a byte that isn't UTF-8 is a glyph of its
// own), so the cursor never lands inside a multi-byte character.
static size_t NextGlyph(const std::string &s, size_t i)
{
  if (i >= s.size()) return s.size();
  return i + Utf8::GlyphLengthIn(s.data() + i, s.size() - i);
}

static size_t PrevGlyph(const std::string &s, size_t i)
{
  size_t at = 0, prev = 0;
  while (at < i && at < s.size()) {
    prev = at;
    at = NextGlyph(s, at);
  }
  return prev;
}

// The glyph boundary at or before i (and never past the end).
static size_t SnapToGlyph(const std::string &s, size_t i)
{
  if (i >= s.size()) return s.size();
  size_t at = 0;
  while (true) {
    size_t next = NextGlyph(s, at);
    if (next > i) return at;
    at = next;
  }
}

// UTF-8 bytes count, so a double click selects "příliš" whole.
static bool IsWordByte(char c)
{
  unsigned char u = (unsigned char)c;
  return u >= 0x80 || isalnum(u) || u == '_';
}

// The callers write buf directly, so cursor and sel_start may be stale.
void TextInput::Clamp()
{
  cursor = SnapToGlyph(buf, cursor);
  if (sel_start != (size_t)-1) sel_start = SnapToGlyph(buf, sel_start);
}

bool TextInput::HasSelection() const
{
  return sel_start != (size_t)-1 && sel_start != cursor;
}

void TextInput::DeleteSelection()
{
  if (HasSelection()) {
    size_t a = std::min(sel_start, cursor);
    size_t b = std::max(sel_start, cursor);
    buf.erase(a, b - a);
    cursor = a;
  }
  sel_start = (size_t)-1;
}

bool TextInput::HandleEvent(SDL_Event &event)
{
  if (!focused) return false;
  Clamp();

  if (event.type == SDL_EVENT_TEXT_INPUT) {
    DeleteSelection();
    buf.insert(cursor, event.text.text);
    cursor += strlen(event.text.text);
    return true;
  }

  if (event.type != SDL_EVENT_KEY_DOWN) return false;

  auto key = event.key.key;
  bool shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
  bool ctrl = (event.key.mod & SDL_KMOD_CTRL) != 0;

  if (ctrl) {
    if (key == SDLK_A) {
      sel_start = 0;
      cursor = buf.size();
      return true;
    }
    if (key == SDLK_C || key == SDLK_X) {
      if (HasSelection()) {
        size_t a = std::min(sel_start, cursor);
        size_t b = std::max(sel_start, cursor);
        SDL_SetClipboardText(buf.substr(a, b - a).c_str());
        if (key == SDLK_X) DeleteSelection();
      }
      return true;
    }
    if (key == SDLK_V) {
      std::string cb = Clipboard::GetText();
      if (!cb.empty()) {
        DeleteSelection();
        buf.insert(cursor, cb);
        cursor += cb.size();
      }
      return true;
    }
  }

  if (key == SDLK_LEFT || key == SDLK_RIGHT || key == SDLK_HOME || key == SDLK_END) {
    // Without Shift, Left/Right collapse a selection to the side they point to.
    if (!shift && HasSelection() && (key == SDLK_LEFT || key == SDLK_RIGHT)) {
      cursor = key == SDLK_LEFT ? std::min(sel_start, cursor) : std::max(sel_start, cursor);
      sel_start = (size_t)-1;
      return true;
    }
    if (shift && sel_start == (size_t)-1) sel_start = cursor;
    if (!shift) sel_start = (size_t)-1;
    if (key == SDLK_LEFT) cursor = PrevGlyph(buf, cursor);
    else if (key == SDLK_RIGHT) cursor = NextGlyph(buf, cursor);
    else if (key == SDLK_HOME) cursor = 0;
    else cursor = buf.size();
    return true;
  }

  if (key == SDLK_BACKSPACE || key == SDLK_DELETE) {
    if (HasSelection()) {
      DeleteSelection();
      return true;
    }
    sel_start = (size_t)-1;
    if (key == SDLK_BACKSPACE) {
      size_t prev = PrevGlyph(buf, cursor);
      buf.erase(prev, cursor - prev);
      cursor = prev;
    } else {
      buf.erase(cursor, NextGlyph(buf, cursor) - cursor);
    }
    return true;
  }
  return false;
}

bool TextInput::Render(UiBuilder &ui, const char *placeholder, bool expand, const char *id)
{
  Clamp();

  ui.BeginRow();
    ui.SetID(id && *id ? id : placeholder);
    ui.SetInteractive(true);
    if (expand) {
      ui.SetDims(ui.DimProp(1), ui.DimAuto());
    } else {
      ui.SetDims(ui.DimAuto(), ui.DimAuto());
    }
    ui.SetPadding(8, 4);
    ui.SetColor(this->focused ? 0x555555FF : 0x3A3A3AFF);
    ui.SetBorder(this->focused ? 0x6688CCFF : 0x444444FF);
    if (ui.IsHovered()) {
      ui.SetColor(0x4A4A4AFF);
    }
    
    bool clicked = ui.IsClicked();
    bool pressed = ui.IsPressed();
    
    if (clicked || pressed) {
      this->focused = true;
      
      float mx = ui.focus->mouse_x;
      // We are currently building the outer row, so we don't have the inner row's hash yet.
      // But we can approximate it.
      float local_x = mx - 8;
      FocusElement* el = ui.focus->Get(ui.current->hash);
      if (el) local_x -= el->rect.x;
      
      size_t target_cursor = 0;
      if (local_x > 0) {
        float closest_dist = 1e9;
        for (size_t i = 0; ; i = NextGlyph(buf, i)) {
          float w = GetTextSize(*ui.res, "font.ui", buf.substr(0, i)).x;
          float dist = std::abs(w - local_x);
          if (dist < closest_dist) {
            closest_dist = dist;
            target_cursor = i;
          }
          if (i >= buf.size()) break;
        }
      }

      int clicks = ui.GetClicks();
      if (clicked && clicks == 2) {
        int start = target_cursor;
        while (start > 0 && IsWordByte(buf[start - 1])) start--;
        int end = target_cursor;
        while (end < (int)buf.size() && IsWordByte(buf[end])) end++;
        sel_start = start;
        cursor = end;
      } else if (clicked && clicks >= 3) {
        sel_start = 0;
        cursor = buf.size();
      } else if (pressed) {
        if (clicked) {
           sel_start = (size_t)-1;
           cursor = target_cursor;
        } else {
           if (sel_start == (size_t)-1) sel_start = cursor;
           cursor = target_cursor;
        }
      }
    } else if (ui.focus->mouse_down) {
      this->focused = false;
    }

    // Scrollable inner row
    ui.SetOverflow(UiOverflow::SCROLL, UiOverflow::CLIP);
    ui.HideScrollbar();
    if (this->focused && ui.current) {
        if (auto *elem = ui.focus->Get(ui.current->hash)) {
            // Keep the cursor in view: its x is the width of the text before it.
            float cx = ui.res ? GetTextSize(*ui.res, "font.ui", std::string_view(buf).substr(0, cursor)).x : 0.0f;
            float viewport = elem->rect.w > 0 ? elem->rect.w : 200;
            if (-elem->scroll.x > cx) elem->scroll.x = -cx;
            else if (-elem->scroll.x + viewport < cx + 20) elem->scroll.x = -(cx + 20 - viewport);
        }
    }
    ui.BeginRow();
      ui.SetDims(ui.DimAuto(), ui.DimAuto());
      
      if (buf.empty() && !this->focused) {
        ui.MediaText("font.ui", placeholder, 0x888888FF);
      } else {
        size_t a = cursor, b = cursor;
        if (sel_start != (size_t)-1) {
          a = std::min(sel_start, cursor);
          b = std::max(sel_start, cursor);
        }
        
        std::string before = buf.substr(0, a);
        std::string selected = buf.substr(a, b - a);
        std::string after = buf.substr(b);

        if (!before.empty()) {
          ui.MediaText("font.ui", before, 0xFFFFFFFF);
        }

        if (sel_start != (size_t)-1 && !selected.empty()) {
          ui.BeginRow();
            ui.SetDims(ui.DimAuto(), ui.DimAuto());
            ui.SetColor(0x6688CCAA);
            ui.MediaText("font.ui", selected, 0xFFFFFFFF);
          ui.End();
        }

        if (this->focused && (sel_start == (size_t)-1 || sel_start == cursor)) {
          // cursor
          float text_height = GetTextSize(*ui.res, "font.ui", "").y;
          ui.BeginColumn();
            ui.SetDims(ui.DimPx(2), ui.DimPx(text_height));
            ui.SetColor(0xAAAAAAFF);
          ui.End();
        }

        if (!after.empty()) {
          ui.MediaText("font.ui", after, 0xFFFFFFFF);
        }
      }
    ui.End();
  ui.End();

  return clicked;
}
