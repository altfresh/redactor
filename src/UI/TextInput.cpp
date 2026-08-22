#include "TextInput.hpp"
#include <cstring>
#include <algorithm>

bool TextInput::HandleEvent(SDL_Event &event)
{
  if (!focused) return false;

  if (event.type == SDL_EVENT_TEXT_INPUT) {
    buf.insert(cursor, event.text.text);
    cursor += strlen(event.text.text);
    return true;
  }
  
  if (event.type == SDL_EVENT_KEY_DOWN) {
    auto key = event.key.key;
    if (key == SDLK_LEFT) {
      if (cursor > 0) {
        // basic UTF-8 skip back (very naive, assumes standard ASCII or just steps by 1 byte)
        cursor--;
      }
      return true;
    } else if (key == SDLK_RIGHT) {
      if (cursor < buf.size()) {
        cursor++;
      }
      return true;
    } else if (key == SDLK_HOME) {
      cursor = 0;
      return true;
    } else if (key == SDLK_END) {
      cursor = buf.size();
      return true;
    } else if (key == SDLK_BACKSPACE) {
      if (cursor > 0) {
        cursor--;
        buf.erase(cursor, 1);
      }
      return true;
    } else if (key == SDLK_DELETE) {
      if (cursor < buf.size()) {
        buf.erase(cursor, 1);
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
    if (clicked) {
      this->focused = true;
    }

    // Scrollable inner row
    ui.SetOverflow(UiOverflow::SCROLL, UiOverflow::CLIP);
    ui.BeginRow();
      ui.SetDims(ui.DimAuto(), ui.DimAuto());
      
      if (buf.empty() && !this->focused) {
        ui.MediaText("font.ui", placeholder, 0x888888FF);
      } else {
        std::string before = buf.substr(0, cursor);
        std::string after = buf.substr(cursor);

        if (!before.empty()) {
          ui.MediaText("font.ui", before, 0xFFFFFFFF);
        }

        if (this->focused) {
          // cursor
          ui.BeginColumn();
            ui.SetDims(ui.DimPx(2), ui.DimPx(16));
            ui.SetColor(0xAAAAAAFF);
          ui.End();
        } else if (buf.empty()) {
          // still show placeholder if empty but focused and typing? Wait, if empty and focused, it hits the `else` branch
          // wait, if buf.empty() and focused, before and after are empty, and it draws cursor.
          // But it's good to show placeholder even when focused if empty!
          // So let's draw placeholder with low opacity if empty.
          // Since it's absolutely positioned? We don't have absolute positioning.
          // So just no placeholder when focused.
        }

        if (!after.empty()) {
          ui.MediaText("font.ui", after, 0xFFFFFFFF);
        }
      }
    ui.End();
  ui.End();

  return clicked;
}
