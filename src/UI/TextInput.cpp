#include "TextInput.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Basics/Clipboard.hpp"
#include <cstring>
#include <algorithm>

bool TextInput::HandleEvent(SDL_Event &event)
{
  if (!focused) return false;

  if (event.type == SDL_EVENT_TEXT_INPUT) {
    if (sel_start != (size_t)-1) {
      if (sel_start != cursor) {
        size_t a = std::min(sel_start, cursor);
        size_t b = std::max(sel_start, cursor);
        buf.erase(a, b - a);
        cursor = a;
      }
      sel_start = (size_t)-1;
    }
    buf.insert(cursor, event.text.text);
    cursor += strlen(event.text.text);
    return true;
  }
  
  if (event.type == SDL_EVENT_KEY_DOWN) {
    auto key = event.key.key;
    bool shift = (SDL_GetModState() & SDL_KMOD_SHIFT) != 0;

    bool ctrl = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;

    if (ctrl) {
      if (key == SDLK_A) {
        sel_start = 0;
        cursor = buf.size();
        return true;
      }
      if (key == SDLK_C || key == SDLK_X) {
        if (sel_start != (size_t)-1 && sel_start != cursor) {
          size_t a = std::min(sel_start, cursor);
          size_t b = std::max(sel_start, cursor);
          std::string selected = buf.substr(a, b - a);
          SDL_SetClipboardText(selected.c_str());
          if (key == SDLK_X) {
            buf.erase(a, b - a);
            cursor = a;
            sel_start = (size_t)-1;
          }
        }
        return true;
      }
      if (key == SDLK_V) {
        std::string cb = Clipboard::GetText();
        if (!cb.empty()) {
          if (sel_start != (size_t)-1 && sel_start != cursor) {
            size_t a = std::min(sel_start, cursor);
            size_t b = std::max(sel_start, cursor);
            buf.erase(a, b - a);
            cursor = a;
            sel_start = (size_t)-1;
          }
          buf.insert(cursor, cb);
          cursor += cb.size();
        }
        return true;
      }
    }

    if (key == SDLK_LEFT || key == SDLK_RIGHT || key == SDLK_HOME || key == SDLK_END) {
      if (shift && sel_start == (size_t)-1) sel_start = cursor;
      if (!shift) sel_start = (size_t)-1;
    }

    if (key == SDLK_LEFT) {
      if (cursor > 0) cursor--;
      return true;
    } else if (key == SDLK_RIGHT) {
      if (cursor < buf.size()) cursor++;
      return true;
    } else if (key == SDLK_HOME) {
      cursor = 0;
      return true;
    } else if (key == SDLK_END) {
      cursor = buf.size();
      return true;
    } else if (key == SDLK_BACKSPACE || key == SDLK_DELETE) {
      if (sel_start != (size_t)-1 && sel_start != cursor) {
        size_t a = std::min(sel_start, cursor);
        size_t b = std::max(sel_start, cursor);
        buf.erase(a, b - a);
        cursor = a;
        sel_start = (size_t)-1;
        return true;
      }
      if (key == SDLK_BACKSPACE) {
        if (cursor > 0) {
          cursor--;
          buf.erase(cursor, 1);
        }
      } else {
        if (cursor < buf.size()) {
          buf.erase(cursor, 1);
        }
      }
      return true;
    }
  }
  return false;
}

bool TextInput::Render(UiBuilder &ui, const char *placeholder, bool expand)
{
  if (cursor > buf.size()) cursor = buf.size();

  ui.BeginRow();
    ui.SetID(placeholder);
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
        for (size_t i = 0; i <= buf.size(); i++) {
          float w = GetTextSize(*ui.res, "font.ui", buf.substr(0, i)).x;
          float dist = std::abs(w - local_x);
          if (dist < closest_dist) {
            closest_dist = dist;
            target_cursor = i;
          }
        }
      }

      int clicks = ui.GetClicks();
      if (clicked && clicks == 2) {
        int start = target_cursor;
        while (start > 0 && isalnum(buf[start - 1])) start--;
        int end = target_cursor;
        while (end < (int)buf.size() && isalnum(buf[end])) end++;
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
            // approximate cursor tracking
            float cx = this->cursor * 12.0f; // rough estimate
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
