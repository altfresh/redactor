#include "TerminalTab.hpp"
#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Redactor_Views.hpp"
#include "UI/PixelScale.hpp"
#include "Doctor/Doctor.hpp"
#include "Basics/FS.hpp"
#include "Basics/Paths.hpp"
#include "Services/GitService.hpp"
#include "Redactor/MarkdownView.hpp"
#include "Redactor/ActionMenu.hpp"
#include "Redactor/ContextMenu.hpp"
#include "Redactor/Popup.hpp"
#include "Redactor/ColorPicker.hpp"
#include "Redactor/WebTabs.hpp"
#include "Redactor/PickerNav.hpp"
#include "SDL3/SDL_events.h"
#include "SDL3/SDL_keyboard.h"
#include "SDL3/SDL_mouse.h"
#include "SDL3/SDL_timer.h"
#include <algorithm>
#include <filesystem>
#include <span>
#include <string_view>

void RedactorWindow::HandleTouchFinger(SDL_Event &event)
{
  int win_w = 0, win_h = 0;
  SDL_GetWindowSize(this->sdl_window, &win_w, &win_h);
  // Touch coordinates are normalized to the window, in logical units.
  F32 x = event.tfinger.x * win_w * this->pixel_ratio;
  F32 y = event.tfinger.y * win_h * this->pixel_ratio;
  F32 dy = event.tfinger.dy * win_h * this->pixel_ratio;
  auto &fingers = this->touch_fingers;
  auto it = std::find_if(fingers.begin(), fingers.end(),
                         [&](const TouchFinger &f) { return f.id == event.tfinger.fingerID; });

  if (event.type == SDL_EVENT_FINGER_DOWN) {
    if (it == fingers.end()) fingers.push_back({event.tfinger.fingerID, x, y});
    return;
  }
  if (event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) {
    if (it != fingers.end()) fingers.erase(it);
    return;
  }
  if (it == fingers.end() || fingers.size() < 2) {
    if (it != fingers.end()) { it->x = x; it->y = y; }
    return;
  }

  // Two or more fingers: each one's movement counts for its share of the drag,
  // and the editor under their middle is the one that scrolls.
  it->x = x;
  it->y = y;
  F32 cx = 0, cy = 0;
  for (const TouchFinger &f : fingers) {
    cx += f.x;
    cy += f.y;
  }
  cx /= fingers.size();
  cy /= fingers.size();
  SDL_FPoint mid = {cx, cy};
  for (auto *leaf : this->dock.GetAllLeaves()) {
    if (leaf->editor_index < 0) continue;
    auto *ed = this->app->editor_controller.GetEditorAt(leaf->editor_index);
    if (ed && SDL_PointInRectFloat(&mid, &ed->rect)) {
      ed->ScrollByPixels(-dy / fingers.size(), this->res.pack);
      return;
    }
  }
}

auto RedactorWindow::Event(SDL_Event &event) -> SDL_AppResult
{
  // Scale mouse coordinates from window-logical to pixel space for HiDPI
  ScaleMouseEventToPixels(event, this->pixel_ratio);

  // IME composition: let a screen reader follow the preedit text as it is typed.
  if (event.type == SDL_EVENT_TEXT_EDITING) {
    this->a11y.Composition(event.edit.text ? event.edit.text : "");
  }

  // With two fingers down, the first finger's emulated mouse drag must not
  // select while the text scrolls.
  if (event.type == SDL_EVENT_MOUSE_MOTION && this->touch_fingers.size() >= 2) {
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT &&
      this->HandleToastClick(event.button.x, event.button.y)) {
    return SDL_APP_CONTINUE;
  }

  // A press outside the Agent panel's open picker only closes it: it doesn't
  // also move the editor's cursor or press a button. Not under the popups and
  // menus drawn over the panel, which keep their clicks.
  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !this->IsPopupOpen() && !this->action_menu.open &&
      !this->file_switcher.open && !this->symbol_picker.open && !this->plugin_quick_pick.open && !this->color_picker.open && !this->context_menu.open &&
      AgentPressOutsidePicker(*this, event.button.x, event.button.y)) {
    return SDL_APP_CONTINUE;
  }

  // Without a file watcher, coming back to the window is when files changed
  // elsewhere (a terminal, another program) show up in the tree.
  if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED && !this->file_watcher.Available()) {
    this->app->FilesChanged();
  }
  // And when open files may have been written elsewhere.
  if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
    this->app->disk_check_due = true;
  }
  if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
    this->app->autosaver.OnFocusLost(*this->app);
  }
  // Terminals tell their programs (focus reports, ?1004)
  if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED || event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
    for (Box<TerminalUI> *term : this->AllTerminals()) (*term)->window_focused = event.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
  }

  // Terminal mode: keys go to the shell, not to the editor's shortcuts
  // (Ctrl+W, Ctrl+S, F5... mean something to the programs running there).
  // Only the tab shortcuts are kept. Mouse events take the usual path.
  if (this->app->terminal_only &&
      (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP || event.type == SDL_EVENT_TEXT_INPUT)) {
    // Its Settings: Ctrl+, (Cmd+, on macOS) opens and closes them; while
    // open, keys go to their text fields, and Escape goes back.
    bool settings_key = event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_COMMA &&
                        (event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI));
    if (settings_key) {  // with Ctrl or Cmd held, no text comes after it
      this->terminal_settings_open = !this->terminal_settings_open;
      return SDL_APP_CONTINUE;
    }
    if (this->terminal_settings_open) {
      if (this->settings_view.HandleEvent(*this, event)) return SDL_APP_CONTINUE;
      if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
        this->terminal_settings_open = false;
      }
      return SDL_APP_CONTINUE;
    }
    if (event.type == SDL_EVENT_KEY_DOWN && (event.key.mod & SDL_KMOD_CTRL)) {
      bool shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
      size_t count = this->terminals.size();
      if (shift && event.key.key == SDLK_T) {
        this->CreateTerminal();
        return SDL_APP_CONTINUE;
      }
      if (shift && event.key.key == SDLK_W) {
        this->CloseTerminal(this->active_terminal_idx);  // Frame closes the window after the last one
        return SDL_APP_CONTINUE;
      }
      if (count > 0 && (event.key.key == SDLK_PAGEUP || event.key.key == SDLK_PAGEDOWN)) {
        size_t step = (event.key.key == SDLK_PAGEDOWN) ? 1 : count - 1;
        this->active_terminal_idx = (this->active_terminal_idx + step) % count;
        this->terminal_ui = this->terminals[this->active_terminal_idx].get();
        return SDL_APP_CONTINUE;
      }
    }
    // Not GetActiveTerminal(): with the last tab just closed it would open a new one.
    if (!this->terminals.empty()) {
      TerminalUI *term = this->GetActiveTerminal();
      term->is_focused = true;
      term->Event(event);
    }
    return SDL_APP_CONTINUE;
  }

  // A key-down that was a shortcut: its character isn't typed too (the "V"
  // of Ctrl+W V). The text event comes right after the key-down, if at all.
  if (event.type == SDL_EVENT_KEY_DOWN) {
    this->drop_text_input = false;
  } else if (event.type == SDL_EVENT_TEXT_INPUT && this->drop_text_input) {
    this->drop_text_input = false;
    return SDL_APP_CONTINUE;
  }

  // Keybinding capture for settings or keybindings view
  bool waiting = this->settings_view.waiting_for_key || this->keybindings_view.waiting_for_key;
  if (waiting && event.type == SDL_EVENT_KEY_DOWN) {
    this->drop_text_input = true;
    // A chord like Ctrl+B delivers a key-down for Ctrl alone first; ignore
    // bare modifier presses and keep waiting for the actual key. The same
    // for a key that types a character: it can't be a shortcut.
    std::optional<KeyChord> chord = KeyChordFromEvent(event.key);
    if (!chord || (event.key.key != SDLK_ESCAPE && !ParseKeySequence(FormatKeyChord(*chord)))) {
      return SDL_APP_CONTINUE;
    }

    std::string cmd_id = this->keybindings_view.waiting_for_key 
      ? this->keybindings_view.editing_command_id 
      : this->settings_view.editing_command_id;

    if (event.key.key == SDLK_ESCAPE) {
      this->settings_view.waiting_for_key = false;
      this->settings_view.editing_command_id.clear();
      this->keybindings_view.waiting_for_key = false;
      this->keybindings_view.editing_command_id.clear();
    } else {
      std::string shortcut = FormatKeyChord(*chord);
      if (!cmd_id.empty()) {
        this->app->config.keybindings[cmd_id] = shortcut;
        this->app->SaveConfig();
      }
      this->settings_view.waiting_for_key = false;
      this->settings_view.editing_command_id.clear();
      this->keybindings_view.waiting_for_key = false;
      this->keybindings_view.editing_command_id.clear();
    }
    return SDL_APP_CONTINUE;
  }

  // Cancel tab drag on Escape
  if ((this->tab_drag.dragging || this->tab_drag.pending) &&
      event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
    if (this->tab_drag.dragging) {
      SDL_CaptureMouse(false);
    }
    this->tab_drag = {};
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
    RequestCloseWindow(*this);
    return SDL_APP_CONTINUE;
  }

  if (event.type == SDL_EVENT_QUIT) {
    RequestCloseWindow(*this);
    return SDL_APP_CONTINUE;
  }

  // (On Wayland a display's scale can arrive, or change, with no resize.)
  if (event.type == SDL_EVENT_WINDOW_RESIZED || event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
    this->pixel_ratio = SDL_GetWindowPixelDensity(this->sdl_window);
    if (this->pixel_ratio <= 0.0f) this->pixel_ratio = 1.0f;
    this->scale = this->app->config.ui_scale * this->pixel_ratio;
    this->gfx.Resize();
  }

  // Drag resize for sidebar and terminal
  constexpr F32 DRAG_ZONE = 5.0f;
  constexpr F32 MIN_FRACTION = 0.10f;
  constexpr F32 MAX_FRACTION = 0.80f;

  if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_TEXT_INPUT) {
    SDL_HideCursor();
  }

  if (event.type == SDL_EVENT_KEY_DOWN) {
    if (this->accessory_ctrl_latched) {
      event.key.mod = (SDL_Keymod)(event.key.mod | SDL_KMOD_CTRL);
      this->accessory_ctrl_latched = false;
    }
    if (this->accessory_alt_latched) {
      event.key.mod = (SDL_Keymod)(event.key.mod | SDL_KMOD_ALT);
      this->accessory_alt_latched = false;
    }
  }

  if (event.type == SDL_EVENT_MOUSE_MOTION) {
    SDL_ShowCursor();

    F32 mx = event.motion.x;
    F32 my = event.motion.y;
    this->focus.EventMouseMove(mx, my);

    auto &tree_drag = this->file_tree_drag;
    if (!tree_drag.drag_path.empty()) {
      if (!(event.motion.state & SDL_BUTTON_LMASK)) {
        tree_drag = {};  // released outside the window, where we got no button-up
      } else if (!tree_drag.is_dragging) {
        F32 dx = mx - tree_drag.start_x, dy = my - tree_drag.start_y;
        if (dx*dx + dy*dy > 25.0f) tree_drag.is_dragging = true;
      }
    }

    // Handle active drag
    if (this->layout.dragging_sidebar) {
      auto [output_w, output_h] = this->GetOutputSize();
  if (this->gfx.target_w != output_w || this->gfx.target_h != output_h) {
    this->gfx.Resize();
  }
      // The width runs from the panel's far edge to the mouse: on the left the far edge is its left side, on the right its right side.
      F32 new_width;
      if (this->app->config.sidebar_side == "right") {
        F32 panel_right = this->layout.sidebar_edge_x + this->layout.sidebar_width * this->scale;
        new_width = (panel_right - mx) / this->scale;
      } else {
        F32 panel_left = this->layout.sidebar_edge_x - this->layout.sidebar_width * this->scale;
        new_width = (mx - panel_left) / this->scale;
      }
      F32 max_width = (output_w / this->scale) * MAX_FRACTION;
      F32 min_width = (output_w / this->scale) * MIN_FRACTION;
      if (new_width < min_width * 0.5f) {
        // Dragged below half of minimum -> will hide on release
        this->layout.sidebar_width = min_width * 0.5f;
      } else {
        this->layout.sidebar_width = Math::Clamp(new_width, min_width, max_width);
      }
      SDL_SetCursor(this->cursor_ew_resize);
    } else if (this->layout.dragging_terminal) {
      auto [output_w, output_h] = this->GetOutputSize();
  if (this->gfx.target_w != output_w || this->gfx.target_h != output_h) {
    this->gfx.Resize();
  }
      F32 new_height = (output_h - my) / this->scale;
      F32 max_height = (output_h / this->scale) * MAX_FRACTION;
      F32 min_height = (output_h / this->scale) * MIN_FRACTION;
      if (new_height < min_height * 0.5f) {
        this->layout.terminal_height = min_height * 0.5f;
      } else {
        this->layout.terminal_height = Math::Clamp(new_height, min_height, max_height);
      }
      SDL_SetCursor(this->cursor_ns_resize);
    } else if (this->layout.dragging_dock_divider) {
      DockNode *node = this->dock.FindNode(this->layout.dock_drag_node_id);
      if (node) {
        float new_ratio = 0.5f;
        if (node->split == DockSplitDirection::HORIZONTAL && node->computed_rect.w > 0) {
          new_ratio = (mx - node->computed_rect.x) / node->computed_rect.w;
          SDL_SetCursor(this->cursor_ew_resize);
        } else if (node->split == DockSplitDirection::VERTICAL && node->computed_rect.h > 0) {
          new_ratio = (my - node->computed_rect.y) / node->computed_rect.h;
          SDL_SetCursor(this->cursor_ns_resize);
        }
        node->ratio = std::clamp(new_ratio, 0.1f, 0.9f);
      }
    } else {
      // Check hover over drag zones for cursor
      bool on_sidebar_edge = this->layout.show_sidebar && this->layout.show_sidebar_panel
        && mx >= this->layout.sidebar_edge_x - DRAG_ZONE
        && mx <= this->layout.sidebar_edge_x + DRAG_ZONE;
      bool on_terminal_edge = this->layout.show_term
        && my >= this->layout.terminal_edge_y - DRAG_ZONE
        && my <= this->layout.terminal_edge_y + DRAG_ZONE
        && mx >= this->layout.terminal_left_x
        && mx <= this->layout.terminal_right_x;

      auto *editor = this->GetEditor();
      bool on_minimap = editor && this->minimap.show && this->minimap.rect.w > 0
        && mx >= this->minimap.rect.x && mx <= this->minimap.rect.x + this->minimap.rect.w
        && my >= this->minimap.rect.y && my <= this->minimap.rect.y + this->minimap.rect.h;
      // Checking only the *active* pane's editor->rect meant the I-beam
      // cursor only ever showed up over whichever pane was last clicked
      // — hovering text in any other visible split just showed the
      // default arrow. Use whichever pane is actually under the mouse.
      DockNode *hover_leaf = this->dock.FindLeafAt(mx, my);
      Editor *hover_editor = hover_leaf ? this->app->editor_controller.GetEditorAt(hover_leaf->editor_index) : nullptr;
      bool on_editor = hover_editor
        && mx >= hover_editor->rect.x && mx <= hover_editor->rect.x + hover_editor->rect.w
        && my >= hover_editor->rect.y && my <= hover_editor->rect.y + hover_editor->rect.h
        && !on_minimap
        && !hover_editor->vscrollbar.Contains(mx, my) && !hover_editor->hscrollbar.Contains(mx, my);
      bool on_terminal = this->layout.show_term
        && mx >= this->layout.terminal_left_x && mx <= this->layout.terminal_right_x
        && my >= this->layout.terminal_edge_y && my <= this->layout.terminal_bottom_y
        && !(this->GetActiveTerminal() && this->GetActiveTerminal()->scrollbar.Contains(mx, my));

      bool on_fold_chevron = false;
      if (on_editor) {
        I32 fold_line = 0;
        if (hover_editor->HitTestFoldColumn(this->res.pack, mx, my, &fold_line)) {
          for (const auto &fr : hover_editor->fold_ranges) {
            if (fr.start_line == fold_line) { on_fold_chevron = true; break; }
          }
        }
        // A block's crumb or a pinned header: a click goes to it.
        auto over = [&](const Rect &r) { return mx >= r.x && mx < r.x + r.w && my >= r.y && my < r.y + r.h; };
        for (const BreadcrumbHit &hit : hover_editor->breadcrumb_hits) {
          if (hit.crumb.line >= 0 && over(hit.rect)) on_fold_chevron = true;
        }
        for (const StickyHit &hit : hover_editor->sticky_hits) {
          if (my >= hover_editor->TextRect().y && over(hit.rect)) on_fold_chevron = true;
        }
      }

      bool wants_pointer = false;
      if (this->focus.hovered_element_hash != 0) {
        FocusElement *hovered = this->focus.Get(this->focus.hovered_element_hash);
        if (hovered && hovered->pointer_cursor) {
          wants_pointer = true;
        }
      }

      auto dock_hit = this->dock.FindDividerAt(mx, my, DRAG_ZONE * this->pixel_ratio);
      if (this->ScrollbarAt(mx, my)) {
        on_sidebar_edge = on_terminal_edge = false;
        dock_hit = {};
      }

      if (wants_pointer || on_fold_chevron || (this->action_menu.open && this->action_menu.hovered) || (this->file_switcher.open && this->file_switcher.hovered) || (this->symbol_picker.open && this->symbol_picker.hovered) || (this->plugin_quick_pick.open && this->plugin_quick_pick.hovered) || (this->color_picker.open && this->color_picker.hovered)) {
        SDL_SetCursor(this->cursor_pointer);
      } else if (dock_hit) {
        SDL_SetCursor(dock_hit->direction == DockSplitDirection::HORIZONTAL ? this->cursor_ew_resize : this->cursor_ns_resize);
      } else if (on_sidebar_edge) {
        SDL_SetCursor(this->cursor_ew_resize);
      } else if (on_terminal_edge) {
        SDL_SetCursor(this->cursor_ns_resize);
      } else if (on_editor && hover_editor->Web()) {
        SDL_SetCursor(WebTabCursor(*this, *hover_editor));
      } else if (on_editor && hover_editor->IsTableShown()) {
        TableHit hit = hover_editor->Table()->HitTest({mx, my});
        hover_editor->Table()->hover = {mx, my};  // for the sort arrow under the mouse
        if (hit.kind == TableHit::Kind::COLUMN_BORDER || hover_editor->Table()->drag == TableView::Drag::RESIZE) {
          SDL_SetCursor(this->cursor_ew_resize);
        } else {
          SDL_SetCursor(hit.kind == TableHit::Kind::SORT ? this->cursor_pointer : this->cursor_default);
        }
      } else if (on_editor || on_terminal) {
        SDL_SetCursor(this->cursor_text);
      } else {
        SDL_SetCursor(this->cursor_default);
      }
    }
  }

  if (event.type == SDL_EVENT_MOUSE_WHEEL) {
    F32 wx = event.wheel.x;
    F32 wy = event.wheel.y;
    if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
      wx = -wx;
      wy = -wy;
    }
    if ((SDL_GetModState() & SDL_KMOD_CTRL) && wy != 0) {
      F32 delta = wy > 0 ? 0.1f : -0.1f;
      F32 mx = event.wheel.mouse_x;
      F32 my = event.wheel.mouse_y;
      bool on_term = this->layout.show_term &&
                     mx >= this->layout.terminal_left_x && mx <= this->layout.terminal_right_x &&
                     my >= this->layout.terminal_edge_y && my <= this->layout.terminal_bottom_y;
      if (DockNode *leaf = this->dock.FindLeafAt(mx, my); leaf && !on_term) {
        on_term = TerminalViewOf(this->app->editor_controller.GetEditorAt(leaf->editor_index)) != nullptr;
      }
      bool on_sidebar = this->layout.show_sidebar && this->layout.show_sidebar_panel &&
                        (this->app->config.sidebar_side == "right"
                           ? mx >= this->layout.sidebar_edge_x && mx <= this->layout.sidebar_edge_x + this->layout.sidebar_width * this->scale
                           : mx <= this->layout.sidebar_edge_x); // the left panel's right edge
      if (on_term) {
        this->terminal_font_scale = Math::Clamp(this->terminal_font_scale + delta, 0.25f, 4.0f);
        return SDL_APP_CONTINUE;
      } else if (on_sidebar) {
        F32 cur = this->GetSidebarZoom(this->sidebar_view);
        this->SetSidebarZoom(this->sidebar_view, cur + delta);
        return SDL_APP_CONTINUE;
      } else {
        this->font_scale = Math::Clamp(this->font_scale + delta, 0.25f, 4.0f);
        return SDL_APP_CONTINUE;
      }
    }
    this->focus.EventMouseMove((int)event.wheel.mouse_x, (int)event.wheel.mouse_y);
    this->focus.EventMouseWheel(wy, wx);
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
    this->search_view.query_input.focused = false;
    this->search_view.path_input.focused = false;
    this->search_view.replace_input.focused = false;
    AgentBlur(*this, this->focus.hovered_element_hash);
    this->search.buf.focused = false;
    this->search.replace_buf.focused = false;
    this->keybindings_view.filter_input.focused = false;
    this->outline.filter.focused = false;
    this->references_view.focused = false;  // a click hands keyboard focus back to what was clicked
    this->roadmap_view.UnfocusAllInputs();
  }

  if (HandleMenuBarEvent(event)) return SDL_APP_CONTINUE;

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
    F32 mx = event.button.x;
    F32 my = event.button.y;

    bool on_sidebar_edge = this->layout.show_sidebar && this->layout.show_sidebar_panel
      && mx >= this->layout.sidebar_edge_x - DRAG_ZONE
      && mx <= this->layout.sidebar_edge_x + DRAG_ZONE;
    bool on_terminal_edge = this->layout.show_term
      && my >= this->layout.terminal_edge_y - DRAG_ZONE
      && my <= this->layout.terminal_edge_y + DRAG_ZONE
      && mx >= this->layout.terminal_left_x
      && mx <= this->layout.terminal_right_x;
    // Dragging up from the status bar (visible whenever the terminal is
    // hidden) reveals the terminal panel, mirroring on_terminal_edge's
    // resize gesture for the already-open case.
    bool on_hidden_terminal_edge = !this->layout.show_term
      && this->layout.status_bar_top_y > 0
      && my >= this->layout.status_bar_top_y - DRAG_ZONE
      && my <= this->layout.status_bar_top_y + DRAG_ZONE;

    // A scrollbar by a panel's edge keeps the press; the edge can still be
    // grabbed from its other side.
    if (this->ScrollbarAt(mx, my)) {
      on_sidebar_edge = on_terminal_edge = on_hidden_terminal_edge = false;
    }
    auto dock_div = this->dock.FindDividerAt(mx, my, DRAG_ZONE * this->pixel_ratio);
    if (dock_div && !this->ScrollbarAt(mx, my)) {
      this->layout.dragging_dock_divider = true;
      this->layout.dock_drag_node_id = dock_div->node_id;
    } else if (on_sidebar_edge) {
      this->layout.dragging_sidebar = true;
    } else if (on_terminal_edge) {
      this->layout.dragging_terminal = true;
    } else if (on_hidden_terminal_edge) {
      if (this->terminals.empty()) {
        this->CreateTerminal();
      }
      this->layout.show_term = true;
      this->layout.terminal_height = DRAG_ZONE;
      this->layout.dragging_terminal = true;
    } else {
      // Clicking anywhere in a pane — its content, not just its tab bar
      // (tab clicks already activate their leaf via DockTree::SelectTab)
      // — makes it the active pane. Previously nothing did this: only
      // clicking a tab, splitting, closing a leaf, or the pane-nav
      // keyboard shortcuts ever changed active_leaf_id, so clicking
      // straight into an unfocused split's editor never gave it focus.
      DockNode *clicked_leaf = this->dock.FindLeafAt(mx, my);
      if (clicked_leaf && clicked_leaf->id != this->dock.active_leaf_id) {
        this->dock.active_leaf_id = clicked_leaf->id;
      }
      // A press on a pane's terminal takes the keyboard from the panel's now,
      // not next frame, so the same press can start a selection.
      SDL_FPoint press = {mx, my};
      if (TerminalUI *pane = this->PaneTerminal(); pane && SDL_PointInRectFloat(&press, &pane->m_viewport)) {
        for (auto &term : this->terminals) term->is_focused = false;
      }
      this->focus.EventMouseDown(event.button.clicks);
    }
  }

  if (event.type == SDL_EVENT_DROP_BEGIN) {
    this->file_drop_in_progress = true;
    this->file_drop_x = 0;
    this->file_drop_y = 0;
  }

  if (event.type == SDL_EVENT_DROP_POSITION) {
    this->file_drop_in_progress = true;
    this->file_drop_x = event.drop.x;
    this->file_drop_y = event.drop.y;
  }

  if (event.type == SDL_EVENT_DROP_COMPLETE) {
    this->file_drop_in_progress = false;
  }

  if (event.type == SDL_EVENT_DROP_FILE) {
    this->file_drop_in_progress = false;
    if (event.drop.data) {
      if (AgentDropTarget(*this, event.drop.x, event.drop.y)) {
#ifdef REDACTOR_WEB
        std::string dropped = ImportDroppedFile(GetProjectRoot(*this), event.drop.data);
        this->app->FilesChanged();
        AgentAttachFile(*this, dropped);
#else
        AgentAttachFile(*this, event.drop.data);
#endif
        return SDL_APP_CONTINUE;
      }
#ifdef REDACTOR_WEB
      // SDL writes dropped files to a scratch dir in MEMFS, which isn't
      // persisted. Copy the file into the open project (the IndexedDB-backed
      // /workspace, see misc/shell_web.html) so edits survive a reload.
      std::string dropped = ImportDroppedFile(GetProjectRoot(*this), event.drop.data);
      this->app->FilesChanged();
      OpenFile(*this, dropped);
#else
      OpenFile(*this, event.drop.data);
#endif
    }
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
    // Tab drag resolution — must run before EventMouseUp
    if (this->tab_drag.dragging) {
      SDL_CaptureMouse(false);

      // Within-window reorder only; cancel if mouse is outside
      auto [out_w, out_h] = this->GetOutputSize();
      F32 mx = (F32)this->focus.mouse_x;
      F32 my = (F32)this->focus.mouse_y;

      if (mx >= 0 && mx < out_w && my >= 0 && my < out_h) {
        if (this->tab_drag.drop_leaf_id != 0 && this->tab_drag.drop_split_dir != DockSplitDirection::NONE) {
          // Remove the dragged tab from its source leaf BEFORE splitting.
          // Split() moves the drop target leaf's *entire* current tabs
          // vector into one of its two new children — when the drop
          // target is the same leaf the tab is being dragged from (the
          // common gesture: dragging one of a pane's own tabs to that
          // same pane's edge), removing it afterward instead operated on
          // a node that Split() had already turned into a non-leaf split
          // container with its tabs cleared, so the erase silently
          // no-op'd and the dragged tab ended up in both the
          // already-relocated group and the freshly created leaf —
          // visibly duplicated.
          DockNode *old_leaf = this->dock.FindNode(this->tab_drag.source_leaf_id);
          if (old_leaf && this->tab_drag.source_position >= 0 && this->tab_drag.source_position < (int)old_leaf->tabs.size()) {
            old_leaf->tabs.erase(old_leaf->tabs.begin() + this->tab_drag.source_position);
            if (old_leaf->tabs.empty()) old_leaf->editor_index = -1;
            else {
              old_leaf->active_tab_index = std::min(old_leaf->active_tab_index, old_leaf->tabs.size() - 1);
              old_leaf->editor_index = old_leaf->tabs[old_leaf->active_tab_index];
            }
          }

          this->dock.Split(this->tab_drag.drop_leaf_id, this->tab_drag.drop_split_dir, 0.5f, this->tab_drag.drop_split_first);

          // Set the dragged tab as the active editor in the new active leaf
          DockNode *new_leaf = this->dock.GetActiveLeaf();
          if (new_leaf) {
            new_leaf->tabs.push_back(this->tab_drag.editor_index);
            new_leaf->active_tab_index = new_leaf->tabs.size() - 1;
            new_leaf->editor_index = this->tab_drag.editor_index;
          }

          // If the drag was cross-pane (old_leaf != the leaf just split)
          // and that was old_leaf's last tab, it's still a leaf — just an
          // empty one — and needs closing, same as ReorderTab's cross-leaf
          // case. IsLeaf() naturally excludes the same-pane-split case,
          // where old_leaf became the split container itself.
          if (old_leaf && old_leaf->IsLeaf() && old_leaf->tabs.empty() && this->dock.LeafCount() > 1) {
            this->pending_close_leaves.push_back(old_leaf->id);
          }
        } else {
          // drop_zones holds every pane's tab-bar zones mixed into one
          // vector (each PutPaneTabBar call appends to it). Scoping to
          // the leaf actually under the cursor first — instead of
          // scanning the whole mixed list by x-coordinate alone — is
          // what makes dropping onto a specific pane's tab bar actually
          // land there instead of wherever an unrelated pane's zone
          // happened to have a bigger center_x.
          DockNode *drop_leaf = this->dock.FindLeafAt(mx, my);
          uint64_t target_leaf_id = drop_leaf ? drop_leaf->id : this->tab_drag.source_leaf_id;

          std::vector<int> zone_idx_here;
          for (int z = 0; z < (int)this->tab_drag.drop_zones.size(); z++) {
            if (this->tab_drag.drop_zones[z].leaf_id == target_leaf_id) zone_idx_here.push_back(z);
          }

          int drop_pos = (int)zone_idx_here.size();
          for (int zi = 0; zi < (int)zone_idx_here.size(); zi++) {
            if (mx < this->tab_drag.drop_zones[zone_idx_here[zi]].center_x) {
              drop_pos = zi;
              break;
            }
          }
          ReorderTab(*this, this->tab_drag.source_leaf_id, this->tab_drag.source_position, target_leaf_id, drop_pos);
        }
      } else if (GlobalMouseIsReliable() && this->tab_drag.source_position >= 0) {
        // Let go outside the window: onto another Redactor window moves the
        // tab there, onto the desktop opens a window for it. Where the
        // desktop-wide position isn't known (Wayland), the drag just cancels.
        float gx = 0, gy = 0;
        SDL_GetGlobalMouseState(&gx, &gy);
        DropTabOutsideWindow(*this, this->tab_drag.source_leaf_id, (size_t)this->tab_drag.source_position, gx, gy);
      }
      // Otherwise the drag cancels: the tab stays in place.

      this->tab_drag = {};
    }
    if (this->tab_drag.pending) {
      this->tab_drag = {};
    }

    if (this->layout.dragging_sidebar) {
      auto [output_w, output_h] = this->GetOutputSize();
  if (this->gfx.target_w != output_w || this->gfx.target_h != output_h) {
    this->gfx.Resize();
  }
      F32 min_width = (output_w / this->scale) * MIN_FRACTION;
      if (this->layout.sidebar_width < min_width) {
        this->layout.show_sidebar_panel = false;
        this->layout.sidebar_width = 400;
      }
      this->layout.dragging_sidebar = false;
      SDL_SetCursor(this->cursor_default);
    } else if (this->layout.dragging_terminal) {
      auto [output_w, output_h] = this->GetOutputSize();
  if (this->gfx.target_w != output_w || this->gfx.target_h != output_h) {
    this->gfx.Resize();
  }
      F32 min_height = (output_h / this->scale) * MIN_FRACTION;
      if (this->layout.terminal_height < min_height) {
        this->layout.show_term = false;
        this->layout.terminal_height = 300;
        this->terminal_ui->is_focused = false;
        if (this->GetEditor()) {
          this->GetEditor()->is_focused = true;
        }
      }
      this->layout.dragging_terminal = false;
      SDL_SetCursor(this->cursor_default);
    } else if (this->layout.dragging_dock_divider) {
      this->layout.dragging_dock_divider = false;
      this->layout.dock_drag_node_id = 0;
      SDL_SetCursor(this->cursor_default);
    } else {
      this->focus.EventMouseUp();
    }

    if (!this->file_tree_drag.drag_path.empty()) {
      FileTreeDragState drag = std::move(this->file_tree_drag);
      this->file_tree_drag = {};
      if (!drag.is_dragging) {
        ClickFileTreeItem(*this, drag.drag_path);
      } else if (!drag.drop_target.empty()) {
        MoveFileTreeItem(*this, drag.drag_path, drag.drop_target);
      }
    }
  }

  // Closed once the next frame has handled the click (PutContextMenu): a
  // quick click's release can arrive before the frame that runs the item.
  if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
    this->context_menu.closing = this->context_menu.open;
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_RIGHT) {
    // Resolved against the zones registered last frame (RegisterContextZone).
    // If none contains the click, PutContextMenu shows no menu.
    // A click on the open menu itself is not a click on what lies under it.
    FocusElement *menu_fe = this->context_menu.open && this->context_menu.hash ? this->focus.Get(this->context_menu.hash) : nullptr;
    SDL_FPoint click = {event.button.x, event.button.y};
    if (menu_fe && SDL_PointInRectFloat(&click, &menu_fe->rect)) return SDL_APP_CONTINUE;
    this->context_menu = {};
    this->context_menu.open = true;
    this->context_menu.pos = Vector2f{event.button.x, event.button.y};
    if (const ContextZoneEntry *z = this->FindContextZone(this->context_menu.pos)) {
      this->context_menu.zone = z->zone;
      this->context_menu.target_path = z->target_path;
      this->context_menu.leaf_id = z->leaf_id;
      this->context_menu.tab_pos = z->tab_pos;
      // Moving the cursor / table selection has to happen with this press,
      // before the editors see it, so it is not deferred to the build.
      if (z->zone == ContextZone::EDITOR) TargetEditorAt(*this, z->leaf_id, event.button.x, event.button.y);
    }
  }

  // Escape closes an open context menu, and goes no further (to the editor under it).
  if (this->context_menu.open && event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
    this->context_menu = {};
    return SDL_APP_CONTINUE;
  }

  // Double-clicking empty titlebar space toggles fullscreen, matching the
  // native-titlebar convention most window managers already support.
  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT && event.button.clicks == 2) {
    U64 hover_hash = this->focus.GetImmediateHoverHash({event.button.x, event.button.y});
    if (hover_hash != 0 && hover_hash == this->titlebar_hash) {
      bool is_fullscreen = (SDL_GetWindowFlags(this->sdl_window) & SDL_WINDOW_FULLSCREEN) != 0;
      SDL_SetWindowFullscreen(this->sdl_window, !is_fullscreen);
    }
  }

  if (this->HandleInputLayers(event)) return SDL_APP_CONTINUE;


  // Minimap click/drag handling
  bool minimap_handled = false;

  if (this->GetEditor() && this->minimap.show && this->minimap.rect.w > 0) {
    auto *mm_editor = this->GetEditor();

    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
        event.button.button == SDL_BUTTON_LEFT) {
      SDL_FPoint mp = {event.button.x, event.button.y};

      if (SDL_PointInRectFloat(&mp, &this->minimap.rect)) {
        this->minimap.dragging = true;

        F32 line_height =
          TTF_GetFontSize(this->res.pack.GetFont("font.code")) * 1.5f;
        F32 content_height =
          line_height * mm_editor->buffer.lines.size();

        mm_editor->target_scroll = MinimapMapClick(
          this->minimap.rect,
          event.button.y,
          mm_editor->buffer,
          content_height,
          mm_editor->TextRect().h
        );

        minimap_handled = true;
      }
    }

    if (event.type == SDL_EVENT_MOUSE_MOTION && this->minimap.dragging) {
      F32 line_height =
        TTF_GetFontSize(this->res.pack.GetFont("font.code")) * 1.5f;
      F32 content_height =
        line_height * mm_editor->buffer.lines.size();

      mm_editor->target_scroll = MinimapMapClick(
        this->minimap.rect,
        event.motion.y,
        mm_editor->buffer,
        content_height,
        mm_editor->TextRect().h
      );

      minimap_handled = true;
    }

    if (event.type == SDL_EVENT_MOUSE_BUTTON_UP &&
        event.button.button == SDL_BUTTON_LEFT) {
      if (this->minimap.dragging) {
        this->minimap.dragging = false;
        minimap_handled = true;
      }
    }
  }

  // Forward event only if:
  // - minimap didn't consume it
  // - not dragging sidebar/terminal/dock divider/tab
  if (!minimap_handled &&
      !this->layout.dragging_sidebar &&
      !this->layout.dragging_terminal &&
      !this->layout.dragging_dock_divider &&
      !this->tab_drag.dragging &&
      !this->tab_drag.pending &&
      // A press in the file tree: otherwise the focused editor treats the
      // drag as a text selection.
      this->file_tree_drag.drag_path.empty() &&
      // Clicking a context menu or dropdown menu item over the text would
      // move the cursor there before the item acts on it.
      !((this->context_menu.open || this->menu_bar.IsOpen()) && (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_MOTION))) {

    this->SyncPaneTerminals();
    bool term_consumed = false;
    if (this->layout.show_term) {
      if (this->split_terminal && this->GetLeftTerminal() && this->GetRightTerminal()) {
        auto *left = this->GetLeftTerminal();
        auto *right = this->GetRightTerminal();
        bool is_mouse = (event.type == SDL_EVENT_MOUSE_MOTION || 
                         event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || 
                         event.type == SDL_EVENT_MOUSE_BUTTON_UP || 
                         event.type == SDL_EVENT_MOUSE_WHEEL);
        if (is_mouse) {
          SDL_FPoint mouse = {(F32)this->focus.mouse_x, (F32)this->focus.mouse_y};
          if (SDL_PointInRectFloat(&mouse, &right->m_viewport) || right->scrollbar.Dragging()) {
            term_consumed = right->Event(event);
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
              this->FocusTerminal(right);
            }
          } else if (SDL_PointInRectFloat(&mouse, &left->m_viewport) || left->scrollbar.Dragging()) {
            term_consumed = left->Event(event);
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
              this->FocusTerminal(left);
            }
          }
        } else if (this->GetActiveTerminal()) {
          term_consumed = this->GetActiveTerminal()->Event(event);
        }
      } else if (this->GetActiveTerminal()) {
        term_consumed = this->GetActiveTerminal()->Event(event);
      }
    }

    if (!term_consumed) {
      bool is_mouse_event = (event.type == SDL_EVENT_MOUSE_MOTION || 
                             event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || 
                             event.type == SDL_EVENT_MOUSE_BUTTON_UP || 
                             event.type == SDL_EVENT_MOUSE_WHEEL);
      // The hover popup keeps its clicks and its wheel (it scrolls) from the
      // text under it.
      SDL_FPoint mouse = {(F32)this->focus.mouse_x, (F32)this->focus.mouse_y};
      bool over_popup = is_mouse_event && event.type != SDL_EVENT_MOUSE_MOTION && this->hover_popup_rect.w > 0 &&
                        SDL_PointInRectFloat(&mouse, &this->hover_popup_rect);
      // The editor's buttons (Preview, Table View, zoom) are over its text too: a press on one isn't the text's.
      FocusElement *tools = this->focus.Get(this->editor_tools_hash);
      bool over_tools = is_mouse_event && event.type != SDL_EVENT_MOUSE_MOTION && tools &&
                        SDL_PointInRectFloat(&mouse, &tools->rect);
      if (over_popup || over_tools) {
        // the popup's, or the buttons'
      } else if (is_mouse_event) {
        SDL_FPoint mp = mouse;
        for (auto *leaf : this->dock.GetAllLeaves()) {
          if (leaf->editor_index >= 0) {
            auto *ed = this->app->editor_controller.GetEditorAt(leaf->editor_index);
            if (ed) {
              ed->is_hovered = SDL_PointInRectFloat(&mp, &ed->rect);
              if (ed->Event(event, this->res.pack)) {
                if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                  this->dock.active_leaf_id = leaf->id;
                }
                break;
              }
            }
          }
        }
      } else {
        if (this->GetEditor()) {
          this->GetEditor()->Event(event, this->res.pack);
        }
      }
    }

  }

  return SDL_APP_CONTINUE;
}


bool RedactorWindow::HandleAiEditModalEvent(SDL_Event &event)
{
  if (this->ai_edit.open && event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->DismissAiEdit();
        return true;
      }
      if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->ai_edit.show_diff_preview) {
          this->AcceptAiEdit();
          return true;
        } else if (!this->ai_edit.is_generating && !this->ai_edit.input.buf.empty()) {
          this->SendAiEdit();
          return true;
        }
        // Nothing to send yet (empty, or a request already running): the
        // Enter stays in the prompt instead of reaching the editor behind it.
        return true;
      }
  }
  return false;
}

bool RedactorWindow::HandleAiEditPromptEvent(SDL_Event &event)
{
  if (this->ai_edit.open && this->ai_edit.input.focused) {
    if (this->ai_edit.input.HandleEvent(event)) return true;
  }
  return false;
}

bool RedactorWindow::HandleShortcutEvent(SDL_Event &event)
{
  if (event.type == SDL_EVENT_KEY_DOWN && this->DispatchKey(event.key)) {
    this->drop_text_input = true;
    return true;
  }
  return false;
}

bool RedactorWindow::HandleDapReplEvent(SDL_Event &event)
{
  if (this->dap_repl_input.focused) {
    if (event.type == SDL_EVENT_KEY_DOWN && (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER)) {
      if (!this->dap_repl_input.buf.empty()) {
        std::string expr = this->dap_repl_input.buf;
        this->dap_repl_input.buf.clear();
        this->dap_repl_input.cursor = 0;
        this->app->dap.console_output.push_back("> " + expr);
        if (this->app->dap.state == DapSessionState::PAUSED) {
          this->app->dap.EvaluateExpression(expr, [this](const std::string &result) {
            this->app->dap.console_output.push_back("= " + result);
          });
        } else {
          this->app->dap.console_output.push_back("[DAP] Cannot evaluate: debugger is not paused.");
        }
      }
      return true;
    }
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
      this->dap_repl_input.focused = false;
      if (this->GetEditor()) this->GetEditor()->is_focused = true;
      return true;
    }
    if (this->dap_repl_input.HandleEvent(event)) {
      return true;
    }
  }
  return false;
}

bool RedactorWindow::HandleDapTargetEvent(SDL_Event &event)
{
  if (this->dap_target_input.focused) {
    if (event.type == SDL_EVENT_KEY_DOWN && (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER || event.key.key == SDLK_ESCAPE)) {
      this->dap_target_input.focused = false;
      if (this->GetEditor()) this->GetEditor()->is_focused = true;
      return true;
    }
    if (this->dap_target_input.HandleEvent(event)) {
      this->app->dap.cpp_debug_target = this->dap_target_input.buf;
      this->app->crash_recovery.SetSessionState("dap.cpp_target", this->dap_target_input.buf);
      return true;
    }
  }
  return false;
}

bool RedactorWindow::HandleSettingsFieldEvent(SDL_Event &event)
{
  if (this->SettingsInputHasKeys() && this->settings_view.HandleEvent(*this, event)) return true;
  return false;
}

bool RedactorWindow::HandleKeybindingsFilterEvent(SDL_Event &event)
{
  if (this->KeybindingsFilterHasKeys()) {
    if (this->keybindings_view.filter_input.HandleEvent(event)) return true;
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
      this->keybindings_view.filter_input.focused = false;
      return true;
    }
  }
  return false;
}

bool RedactorWindow::HandleOutlineFilterEvent(SDL_Event &event)
{
  if (this->outline.filter.focused) {
    if (this->outline.filter.HandleEvent(event)) {
      return true;
    }
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
      this->outline.filter.focused = false;
      return true;
    }
  }
  return false;
}

bool RedactorWindow::HandleReferencesPanelEvent(SDL_Event &event)
{
  auto &rv = this->references_view;
  if (!rv.focused || this->sidebar_view != SidebarViewKind::REFERENCES ||
      !this->layout.show_sidebar_panel || rv.hits.empty())
    return false;
  if (event.type != SDL_EVENT_KEY_DOWN) return false;

  int n = (int)rv.hits.size();
  switch (event.key.key) {
  case SDLK_DOWN:
    rv.selected = (rv.selected < 0) ? 0 : (rv.selected + 1) % n;
    rv.collapsed.erase(rv.hits[rv.selected].path);  // reveal the group it lands in
    return true;
  case SDLK_UP:
    rv.selected = (rv.selected <= 0) ? n - 1 : rv.selected - 1;
    rv.collapsed.erase(rv.hits[rv.selected].path);
    return true;
  case SDLK_RETURN:
  case SDLK_KP_ENTER:
    // Jump but keep focus, so Up/Down/Enter walks through the references.
    if (rv.selected >= 0 && rv.selected < n) rv.pending_jump = rv.hits[rv.selected];
    return true;
  case SDLK_ESCAPE:
    rv.focused = false;
    if (Editor *ed = this->GetEditor()) ed->Focus();
    return true;
  default:
    return false;
  }
}

bool RedactorWindow::HandleSearchQueryEvent(SDL_Event &event)
{
  if (this->search_view.query_input.focused) {
    if (this->search_view.query_input.HandleEvent(event)) {
      if (this->search_view.path_input.buf.empty()) {
        Buffer *buf = this->GetEditor() ? &this->GetEditor()->buffer : nullptr;
        if (buf) this->search_view.SearchInBuffer(*buf);
      }
      return true;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_DOWN) {
        if (!this->search_view.results.empty()) {
          this->search_view.selected_result = (this->search_view.selected_result + 1) % (int)this->search_view.results.size();
        }
        return true;
      }
      if (event.key.key == SDLK_UP) {
        if (!this->search_view.results.empty()) {
          this->search_view.selected_result = (this->search_view.selected_result > 0)
            ? this->search_view.selected_result - 1
            : (int)this->search_view.results.size() - 1;
        }
        return true;
      }
      if (event.key.key == SDLK_RETURN) {
        if (this->search_view.selected_result >= 0 && this->search_view.selected_result < (int)this->search_view.results.size()) {
          auto &result = this->search_view.results[this->search_view.selected_result];
          this->search_view.query_input.focused = false;
          if (!result.file.empty()) {
            TryOpenFile(*this, result.file);
          }
          Editor *editor = this->GetEditor();
          if (editor) {
            int line0 = result.line - 1;
            editor->cursor_a = {line0, result.column};
            editor->cursor_b = {line0, result.column + (int)this->search_view.query_input.buf.size()};
            editor->CenterScrollToCursor();
            editor->Focus();
          }
        } else {
          if (this->search_view.kind == SearchKind::SEMANTIC) {
            this->search_view.ExecuteSemantic(this->app->llm_service.retriever);
          } else {
            Buffer *buf = nullptr;
            if (this->GetEditor()) {
              buf = &this->GetEditor()->buffer;
            }
            this->search_view.Execute(buf);
          }
        }
        return true;
      }
      if (event.key.key == SDLK_TAB) {
        this->search_view.query_input.focused = false;
        this->search_view.path_input.focused = true;
        return true;
      }
      if (event.key.key == SDLK_ESCAPE) {
        this->search_view.query_input.focused = false;
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleSearchPathEvent(SDL_Event &event)
{
  if (this->search_view.path_input.focused) {
    if (this->search_view.path_input.HandleEvent(event)) {
      return true;
    }
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_RETURN) {
        Buffer *buf = nullptr;
        if (this->GetEditor()) {
          buf = &this->GetEditor()->buffer;
        }
        this->search_view.Execute(buf);
        return true;
      }
      if (event.key.key == SDLK_TAB) {
        this->search_view.path_input.focused = false;
        this->search_view.query_input.focused = true;
        return true;
      }
      if (event.key.key == SDLK_ESCAPE) {
        this->search_view.path_input.focused = false;
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleSearchReplaceEvent(SDL_Event &event)
{
  if (this->search_view.replace_input.focused) {
    if (this->search_view.replace_input.HandleEvent(event)) {
      return true;
    }
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
      this->search_view.replace_input.focused = false;
      return true;
    }
  }
  return false;
}

bool RedactorWindow::HandlePluginModalEvent(SDL_Event &event)
{
  if (this->plugin_modal.open) {
    if (this->plugin_modal.ui_state.HandleEvent(event)) {
      return true;
    }
  }
  return false;
}

bool RedactorWindow::HandlePluginPanelEvent(SDL_Event &event)
{
  if (this->layout.show_sidebar && this->sidebar_view == SidebarViewKind::PLUGIN_PANEL) {
    if (this->app->ext_host.HandlePanelInputEvent(this->plugin_panel, event)) {
      return true;
    }
  }
  return false;
}

bool RedactorWindow::HandleRoadmapInputEvent(SDL_Event &event)
{
  if (this->roadmap_view.HasFocusedInput()) {
    if (this->roadmap_view.HandleInputEvent(event)) {
      return true;
    }
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_RETURN) {
      if (this->roadmap_view.new_feature_input.focused && !this->roadmap_view.new_feature_input.buf.empty()) {
        std::string ms_id = (this->roadmap_view.milestone_filter == "__unassigned__") ? "" : this->roadmap_view.milestone_filter;
        this->roadmap_view.AddFeature(this->roadmap_view.new_feature_input.buf, ms_id);
        this->roadmap_view.new_feature_input.buf.clear();
        this->roadmap_view.new_feature_input.cursor = 0;
        this->roadmap_view.SaveToFile();
      } else if (this->roadmap_view.new_tag_input.focused && !this->roadmap_view.new_tag_input.buf.empty()) {
        if (!this->roadmap_view.selected_feature_id.empty()) {
          this->roadmap_view.AddTag(this->roadmap_view.selected_feature_id, this->roadmap_view.new_tag_input.buf);
          this->roadmap_view.new_tag_input.buf.clear();
          this->roadmap_view.new_tag_input.cursor = 0;
          this->roadmap_view.SaveToFile();
        }
      } else if (this->roadmap_view.new_link_input.focused && !this->roadmap_view.new_link_input.buf.empty()) {
        if (!this->roadmap_view.selected_feature_id.empty()) {
          SourceLink sl = SourceLink::Parse(this->roadmap_view.new_link_input.buf);
          if (!sl.file.empty()) {
            this->roadmap_view.AddSourceLink(this->roadmap_view.selected_feature_id, sl.file, sl.line);
            this->roadmap_view.new_link_input.buf.clear();
            this->roadmap_view.new_link_input.cursor = 0;
            this->roadmap_view.SaveToFile();
          }
        }
      }
      return true;
    }
  }
  return false;
}

// The keys-and-clicks path after the window and mouse pre-passes in Event(),
// first to last: the first layer that takes an event ends it. Popups and modal
// inputs come first (they keep Escape and Enter), then the shortcuts, then the
// text fields (which keep the keys they use), and last the swallow of any key a
// focused field didn't use, so it doesn't reach the editor behind it.
std::span<const RedactorWindow::InputLayer> RedactorWindow::InputLayers()
{
  static const InputLayer layers[] = {

    {"ai-edit-modal", [](RedactorWindow &w, SDL_Event &e) { return w.HandleAiEditModalEvent(e); }},
    {"ai-edit-prompt", [](RedactorWindow &w, SDL_Event &e) { return w.HandleAiEditPromptEvent(e); }},
    {"popup", [](RedactorWindow &w, SDL_Event &e) { return w.HandlePopupEvent(e); }},
    {"action-menu", [](RedactorWindow &w, SDL_Event &e) { return w.HandleActionMenuEvent(e); }},
    {"file-switcher", [](RedactorWindow &w, SDL_Event &e) { return w.HandleFileSwitcherEvent(e); }},
    {"symbol-picker", [](RedactorWindow &w, SDL_Event &e) { return w.HandleSymbolPickerEvent(e); }},
    {"plugin-quick-pick", [](RedactorWindow &w, SDL_Event &e) { return w.HandlePluginQuickPickEvent(e); }},
    {"color-picker", [](RedactorWindow &w, SDL_Event &e) { return w.HandleColorPickerEvent(e); }},
    {"file-rename", [](RedactorWindow &w, SDL_Event &e) { return w.HandleFileRenameEvent(e); }},
    {"file-create", [](RedactorWindow &w, SDL_Event &e) { return w.HandleFileCreateEvent(e); }},
    {"file-picker", [](RedactorWindow &w, SDL_Event &e) { return w.HandleFilePickerEvent(e); }},
    {"find", [](RedactorWindow &w, SDL_Event &e) { return w.HandleSearchEvent(e); }},
    {"lsp-rename", [](RedactorWindow &w, SDL_Event &e) { return w.HandleLspRenameEvent(e); }},
    {"web-tab", [](RedactorWindow &w, SDL_Event &e) { return WebTabHandleEvent(w, e); }},
    {"lsp-code-actions", [](RedactorWindow &w, SDL_Event &e) { return w.HandleLspCodeActionsEvent(e); }},
    {"references-panel", [](RedactorWindow &w, SDL_Event &e) { return w.HandleReferencesPanelEvent(e); }},
    {"agent-picker", [](RedactorWindow &w, SDL_Event &e) { return AgentHandlePickerKey(w, e); }},
    {"shortcuts", [](RedactorWindow &w, SDL_Event &e) { return w.HandleShortcutEvent(e); }},
    {"dap-repl", [](RedactorWindow &w, SDL_Event &e) { return w.HandleDapReplEvent(e); }},
    {"dap-target", [](RedactorWindow &w, SDL_Event &e) { return w.HandleDapTargetEvent(e); }},
    {"agent-prompt", [](RedactorWindow &w, SDL_Event &e) { return AgentHandleEvent(w, e); }},
    {"settings-field", [](RedactorWindow &w, SDL_Event &e) { return w.HandleSettingsFieldEvent(e); }},
    {"keybindings-filter", [](RedactorWindow &w, SDL_Event &e) { return w.HandleKeybindingsFilterEvent(e); }},
    {"outline-filter", [](RedactorWindow &w, SDL_Event &e) { return w.HandleOutlineFilterEvent(e); }},
    {"search-query", [](RedactorWindow &w, SDL_Event &e) { return w.HandleSearchQueryEvent(e); }},
    {"search-path", [](RedactorWindow &w, SDL_Event &e) { return w.HandleSearchPathEvent(e); }},
    {"search-replace", [](RedactorWindow &w, SDL_Event &e) { return w.HandleSearchReplaceEvent(e); }},
    {"plugin-modal", [](RedactorWindow &w, SDL_Event &e) { return w.HandlePluginModalEvent(e); }},
    {"plugin-panel", [](RedactorWindow &w, SDL_Event &e) { return w.HandlePluginPanelEvent(e); }},
    {"roadmap-inputs", [](RedactorWindow &w, SDL_Event &e) { return w.HandleRoadmapInputEvent(e); }},
    {"field-leftover-keys", [](RedactorWindow &w, SDL_Event &e) { return w.HandleFieldLeftoverKeys(e); }},
  };
  return layers;
}

// A key (or text) that a focused field didn't use ends here: it must not reach
// the editor's own key handling (Ctrl+L, select line) or the terminal behind it.
bool RedactorWindow::HandleFieldLeftoverKeys(SDL_Event &event)
{
  if (event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP && event.type != SDL_EVENT_TEXT_INPUT) return false;
  return this->TextFieldHasKeys() || this->roadmap_view.HasFocusedInput();
}

bool RedactorWindow::HandleInputLayers(SDL_Event &event)
{
  for (const InputLayer &layer : InputLayers()) {
    if (layer.handle(*this, event)) return true;
  }
  return false;
}


void RedactorWindow::HandleEditorEvent(const EditorEvent &event)
{
  switch (event.kind) {
    case EditorEvent::Kind::Close: {
      DockNode *leaf = this->dock.GetActiveLeaf();
      if (leaf && leaf->editor_index >= 0) CloseTab(*this, leaf->id, leaf->active_tab_index);
      break;
    }
    case EditorEvent::Kind::SplitHorizontal:
    case EditorEvent::Kind::SplitVertical: {
      auto *leaf = this->dock.FindNode(this->dock.active_leaf_id);
      if (leaf) leaf->editor_index = (int)this->dock.GetActiveLeaf()->editor_index;
      // Vim names a split by its dividing line, the dock by how the panes are
      // laid out: :sp (one above the other) is the dock's VERTICAL, as in
      // Split Editor Down; :vsp (side by side) its HORIZONTAL.
      this->dock.Split(this->dock.active_leaf_id, event.kind == EditorEvent::Kind::SplitHorizontal
                                                      ? DockSplitDirection::VERTICAL
                                                      : DockSplitDirection::HORIZONTAL);
      break;
    }
    case EditorEvent::Kind::OpenFile:
      TryOpenFile(*this, event.path);
      break;
    case EditorEvent::Kind::CreatedFile:
    case EditorEvent::Kind::Saved:
      break; // the app's: see RedactorApp::DrainEditorEvents
    case EditorEvent::Kind::SaveConflict:
      if (Editor *ed = this->GetEditor()) AskSaveOverwrite(*this, *ed);
      break;
  }
}

bool RedactorWindow::HandleMenuBarEvent(SDL_Event &event)
{
  if (!this->menu_bar.IsOpen()) return false;

  if (event.type == SDL_EVENT_KEY_DOWN) {
    switch (event.key.key) {
    case SDLK_ESCAPE: this->menu_bar.Close(); return true;
    case SDLK_DOWN: this->menu_bar.NextItem(); return true;
    case SDLK_UP: this->menu_bar.PrevItem(); return true;
    case SDLK_RIGHT: this->menu_bar.NextMenu(); return true;
    case SDLK_LEFT: this->menu_bar.PrevMenu(); return true;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
      if (const DropdownItem *item = this->menu_bar.GetSelectedItem()) {
        std::string cmd_id = item->command_id;
        this->menu_bar.Close();
        CommandContext ctx(*this);
        this->app->commands.Execute(cmd_id, ctx);
      }
      return true;
    default: break;
    }
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
    SDL_FPoint mp = {event.button.x, event.button.y};
    bool inside_dropdown = false;
    if (FocusElement *panel = this->focus.Get(this->menu_bar.dropdown_panel_hash)) {
      inside_dropdown = SDL_PointInRectFloat(&mp, &panel->rect);
    }
    bool on_menu_bar_btn = false;
    for (const auto &sec : this->menu_bar.sections) {
      if (FocusElement *btn = this->focus.Get(sec.button_hash)) {
        if (SDL_PointInRectFloat(&mp, &btn->rect)) {
          on_menu_bar_btn = true;
          break;
        }
      }
    }

    if (event.button.button == SDL_BUTTON_LEFT && (inside_dropdown || on_menu_bar_btn)) {
      this->focus.EventMouseDown(event.button.clicks);
      return true;
    }

    // A press anywhere else only closes the menu.
    this->menu_bar.Close();
    this->focus.clicked_element_hash = 0;
    if (event.button.button == SDL_BUTTON_LEFT) {
      return true;
    }
  }

  return false;
}

bool RedactorWindow::HandleActionMenuEvent(SDL_Event &event)
{
  if (this->action_menu.open) {
    if (this->action_menu.search.HandleEvent(event)) {
      this->action_menu.selected = 0;
      return true;
    }

    return this->action_menu.HandleNavKey(event);
  }
  return false;
}

void RedactorWindow::AcceptAiEdit()
{
  if (Editor *editor = this->GetEditor()) {
    // Through the editor, not its buffer: the undo step, the parser, the
    // language server and the file's changed state all follow.
    BufferRange range = editor->buffer.SanitizeRange(this->ai_edit.target_range);
    if (range.from > range.to) std::swap(range.from, range.to);
    editor->extra_cursors.clear();
    editor->ApplyEditsAsOneStep({LspTextEdit{
      .start_line = range.from.line, .start_col = range.from.column,
      .end_line = range.to.line, .end_col = range.to.column,
      .new_text = this->ai_edit.proposed_code,
    }});
    editor->cursor_a = range.from;
    editor->cursor_b = editor->cursor_a;
  }
  this->ai_edit.open = false;
}

auto RedactorWindow::Keys() -> Keymap &
{
  const auto &commands = this->app->commands.GetAll();
  const auto &overrides = this->app->config.keybindings;
  // By generation, not count: re-registering a command (a plugin reloaded)
  // replaces it in place, maybe with another shortcut.
  if (this->app->commands.generation != this->keymap_generation || overrides != this->keymap_overrides) {
    this->keymap.Build(commands, overrides);
    this->keymap_generation = this->app->commands.generation;
    this->keymap_overrides = overrides;
  }
  return this->keymap;
}

bool RedactorWindow::TerminalHasKeys()
{
  return this->PanelTerminalHasKeys() || this->PaneTerminalHasKeys();
}

bool RedactorWindow::PaneTerminalHasKeys()
{
  return this->PaneTerminal() && !this->PanelTerminalHasKeys() && !this->TextFieldHasKeys();
}

bool RedactorWindow::PanelTerminalHasKeys() const
{
  return this->layout.show_term && this->terminal_ui && this->terminal_ui->is_focused;
}

bool RedactorWindow::SettingsInputHasKeys()
{
  if (!this->settings_view.FocusedInput()) return false;
  if (this->app->terminal_only) return this->terminal_settings_open;
  Editor *ed = this->GetEditor();
  bool shown = (this->layout.show_sidebar && this->layout.show_sidebar_panel && this->sidebar_view == SidebarViewKind::SETTINGS) || (ed && ed->is_settings);
  return shown;
}

bool RedactorWindow::KeybindingsFilterHasKeys()
{
  Editor *ed = this->GetEditor();
  return this->keybindings_view.filter_input.focused && ed && ed->is_keybindings;
}

bool RedactorWindow::TextFieldHasKeys()
{
  return this->KeybindingsFilterHasKeys() || this->SettingsInputHasKeys() || this->IsPopupOpen() || this->action_menu.open || this->file_switcher.open || this->symbol_picker.open || this->plugin_quick_pick.open || this->color_picker.open ||
         this->file_picker.mode != FilePickerMode::NONE || this->file_ops.rename_open || this->file_ops.create_open ||
         this->lsp_rename.open || (this->ai_edit.open && this->ai_edit.input.focused) || WebAddressHasKeys(*this) ||
         (this->search.show && (this->search.buf.focused || this->search.replace_buf.focused)) ||
         this->search_view.query_input.focused || this->search_view.path_input.focused || this->search_view.replace_input.focused ||
         this->outline.filter.focused ||
         AgentWantsKeyboard(*this) ||
         this->dap_repl_input.focused || this->dap_target_input.focused ||
         (this->plugin_modal.open && this->plugin_modal.ui_state.HasFocus()) ||
         (this->layout.show_sidebar && this->sidebar_view == SidebarViewKind::PLUGIN_PANEL && this->app->ext_host.HasPanelFocus(this->plugin_panel));
}

bool RedactorWindow::EditorHasKeys()
{
  Editor *ed = this->GetEditor();
  return ed && ed->is_focused && !this->TerminalHasKeys() && !this->TextFieldHasKeys();
}

bool RedactorWindow::DispatchKey(const SDL_KeyboardEvent &key)
{
  std::optional<KeyChord> chord = KeyChordFromEvent(key);
  if (!chord) return false; // a modifier alone: a sequence waits through it
  Keymap &keys = this->Keys();

  // The shell's keys stay the shell's (Ctrl+W, Ctrl+P, F5...): only Ctrl+Shift
  // and Cmd shortcuts, and the terminal's own, start a shortcut there.
  bool terminal = this->TerminalHasKeys();
  bool any_command = !terminal || (chord->mods & KEYMOD_CMD) ||
                     (chord->mods & (KEYMOD_CTRL | KEYMOD_SHIFT)) == (KEYMOD_CTRL | KEYMOD_SHIFT);
  if (keys.pending.empty() && !any_command) {
    bool for_terminal = false;
    for (const Keymap::Binding &binding : keys.bindings) {
      if (binding.keys[0] != *chord) continue;
      const Command *cmd = this->app->commands.Get(binding.command);
      if (cmd && cmd->in_terminal) for_terminal = true;
    }
    if (!for_terminal) return false;
  }

  // A focused text field keeps a chord that would only start a sequence
  // (emacs's Ctrl+X, Ctrl+K): that is its cut, not a wait for the next key.
  // Single-chord shortcuts, and a sequence already under way, still run.
  if (keys.pending.empty() && this->TextFieldHasKeys()) {
    bool alone = false, prefix = false;
    for (const Keymap::Binding &binding : keys.bindings) {
      if (binding.keys[0] != *chord) continue;
      (binding.keys.size() == 1 ? alone : prefix) = true;
    }
    if (prefix && !alone) return false;
  }

  Keymap::Result result = keys.Feed(*chord);
  if (result.kind == Keymap::Result::Kind::PENDING) return true;

  // In order, until one will: the next in line gets a key the first passes on.
  bool used = false;
  CommandContext ctx{*this};
  for (const std::string &id : result.commands) {
    const Command *cmd = this->app->commands.Get(id);
    if (!cmd || (!any_command && !cmd->in_terminal)) continue;
    if (cmd->when && !cmd->when(ctx)) continue;
    if (this->app->commands.Execute(id, ctx)) {
      used = true;
      break;
    }
  }
  if (result.feed_again) {
    // The keys before were a sequence that didn't go on with this one (and
    // what they make on their own just ran): this key might be a shortcut
    // itself, the start of another sequence, or the focused field's.
    return this->DispatchKey(key);
  }
  return used;
}


bool RedactorWindow::IsPopupOpen() const
{
  return this->pr_view.dialog.Open() || !this->capability_consents.empty() || this->unsaved.changes || !this->error_view.errors.empty() || this->file_ops.remove_open || this->save_conflict;
}


bool RedactorWindow::HandlePopupEvent(SDL_Event &event)
{
  if (!this->IsPopupOpen()) return false;

  if (event.type == SDL_EVENT_KEY_DOWN) {
    if (event.key.key == SDLK_LEFT || event.key.key == SDLK_UP) {
      this->popup_nav.selected--;
      return true;
    }
    if (event.key.key == SDLK_RIGHT || event.key.key == SDLK_DOWN || event.key.key == SDLK_TAB) {
      this->popup_nav.selected++;
      return true;
    }
    if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
      this->popup_nav.confirm_pressed = true;
      return true;
    }
    if (event.key.key == SDLK_ESCAPE) {
      this->popup_nav.cancel_pressed = true;
      return true;
    }
  }
  return false;
}

bool RedactorWindow::HandleFileSwitcherEvent(SDL_Event &event)
{
  if (this->file_switcher.open) {
    if (this->file_switcher.search.HandleEvent(event)) {
      this->file_switcher.selected = 0;
      return true;
    }

    return this->file_switcher.HandleNavKey(event);
  }
  return false;
}

bool RedactorWindow::HandleSymbolPickerEvent(SDL_Event &event)
{
  auto &picker = this->symbol_picker;
  if (picker.open) {
    if (picker.search.HandleEvent(event)) {
      picker.selected = 0;
      picker.query_changed_ticks = SDL_GetTicks();
      return true;
    }

    return picker.HandleNavKey(event);
  }
  return false;
}


bool RedactorWindow::HandleColorPickerEvent(SDL_Event &event)
{
  auto &picker = this->color_picker;
  if (!picker.open) return false;

  if (picker.hex.HandleEvent(event)) {
    // Once what's typed is a whole color, the grids move to it.
    if (auto color = ParseHexColor(picker.hex.buf)) {
      picker.color = *color;
      picker.hsv = RgbaToHsv(*color);
      picker.hex_invalid = false;
    } else {
      picker.hex_invalid = true;
    }
    return true;
  }

  if (event.type == SDL_EVENT_KEY_DOWN) {
    if (event.key.key == SDLK_ESCAPE) {
      picker.open = false;
      picker.hex.focused = false;
      return true;
    } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
      picker.execute = true;
      return true;
    }
  }
  return false;
}

bool RedactorWindow::HandlePluginQuickPickEvent(SDL_Event &event)
{
  if (this->plugin_quick_pick.open) {
    if (this->plugin_quick_pick.search.HandleEvent(event)) {
      this->plugin_quick_pick.selected = 0;
      return true;
    }

    // Escape also tells the caller that nothing was picked (on_select(nullptr)).
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
      this->plugin_quick_pick.open = false;
      auto cb = std::move(this->plugin_quick_pick.on_select);
      this->plugin_quick_pick.on_select = nullptr;
      if (cb) cb(nullptr);
      return true;
    }
    auto &picker = this->plugin_quick_pick;
    return picker.HandleNavKey(event);
  }
  return false;
}

bool RedactorWindow::HandleSearchEvent(SDL_Event &event)
{
  if (this->search.show) {
    if (this->search.buf.focused && this->search.buf.HandleEvent(event)) {
      this->UpdateSearchMatches();
      return true;
    }
    if (this->search.replace_buf.focused && this->search.replace_buf.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->search.show = false;
        this->search.buf.focused = false;
        this->search.replace_buf.focused = false;
        this->search.replace_mode = false;
        return true;
      } else if (event.key.key == SDLK_TAB) {
        if (this->search.replace_mode) {
          if (this->search.buf.focused) {
            this->search.buf.focused = false;
            this->search.replace_buf.focused = true;
          } else {
            this->search.replace_buf.focused = false;
            this->search.buf.focused = true;
          }
          return true;
        }
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (this->search.replace_buf.focused) {
          if (event.key.mod & SDL_KMOD_ALT) {
            this->ReplaceAllMatches();
          } else {
            this->ReplaceCurrentMatch();
          }
        } else {
          if (event.key.mod & SDL_KMOD_SHIFT) {
            this->SearchPrevMatch();
          } else {
            this->SearchNextMatch();
          }
        }
        return true;
      } else if (event.key.key == SDLK_F3) {
        if (event.key.mod & SDL_KMOD_SHIFT) {
          this->SearchPrevMatch();
        } else {
          this->SearchNextMatch();
        }
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleFileRenameEvent(SDL_Event &event)
{
  if (this->file_ops.rename_open) {
    if (this->file_ops.rename_input.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_ops.rename_open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->file_ops.rename_input.buf.empty()) {
          FileTree::OpResult renamed = FileTree::Rename(this->file_ops.rename_target, this->file_ops.rename_input.buf);
          if (!renamed.error.empty()) {
            this->error_view.Error("Rename failed", renamed.error);
          } else {
            RetargetEditors(*this->app, this->file_ops.rename_target, renamed.path);
          }
          this->app->FilesChanged();
        }
        this->file_ops.rename_open = false;
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleFileCreateEvent(SDL_Event &event)
{
  if (this->file_ops.create_open) {
    if (this->file_ops.create_input.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->file_ops.create_open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->file_ops.create_input.buf.empty()) {
          auto expand_target = [&]() {
            if (this->file_tree.has_value()) {
              for (size_t i = 0; i < this->file_tree->nodes.size(); ++i) {
                if (this->file_tree->nodes[i].path == std::filesystem::path(this->file_ops.create_target_dir)) {
                  this->file_tree->nodes[i].is_open = true;
                  if (!this->file_tree->nodes[i].children_populated) {
                    this->file_tree->PopulateChildren((FileTree::ID)(i + 1));
                  }
                  break;
                }
              }
            }
          };

          if (this->file_ops.create_is_folder) {
            FileTree::OpResult created = FileTree::NewFolder(this->file_ops.create_target_dir, this->file_ops.create_input.buf);
            if (!created.error.empty()) {
              this->error_view.Error("Folder creation failed", created.error);
            } else {
              expand_target();
            }
            this->app->FilesChanged();
          } else {
            FileTree::OpResult created = FileTree::NewFile(this->file_ops.create_target_dir, this->file_ops.create_input.buf);
            if (!created.error.empty()) {
              this->error_view.Error("File creation failed", created.error);
            } else {
              expand_target();
              OpenFile(*this, created.path);
            }
            this->app->FilesChanged();
          }
        }
        this->file_ops.create_open = false;
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleLspRenameEvent(SDL_Event &event)
{
  if (this->lsp_rename.open) {
    if (this->lsp_rename.new_name_input.HandleEvent(event)) {
      return true;
    }

    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->lsp_rename.open = false;
        return true;
      } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
        if (!this->lsp_rename.new_name_input.buf.empty()) {
          if (auto *ed = this->GetEditor()) {
            ed->RequestRename(this->lsp_rename.new_name_input.buf);
          }
        }
        this->lsp_rename.open = false;
        return true;
      }
    }
  }
  return false;
}

bool RedactorWindow::HandleLspCodeActionsEvent(SDL_Event &event)
{
  if (this->lsp_code_actions.open) {
    if (event.type == SDL_EVENT_KEY_DOWN) {
      if (event.key.key == SDLK_ESCAPE) {
        this->lsp_code_actions.open = false;
        return true;
      }
      int count = (int)this->lsp_code_actions.actions.size();
      if (count > 0) {
        if (event.key.key == SDLK_DOWN) {
          this->lsp_code_actions.selected = (this->lsp_code_actions.selected + 1) % count;
          return true;
        } else if (event.key.key == SDLK_UP) {
          this->lsp_code_actions.selected = (this->lsp_code_actions.selected - 1 + count) % count;
          return true;
        } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
          if (this->lsp_code_actions.selected >= 0 && this->lsp_code_actions.selected < count) {
            this->ApplyCodeAction(this->lsp_code_actions.actions[this->lsp_code_actions.selected]);
          }
          this->lsp_code_actions.open = false;
          return true;
        }
      }
    }
  }
  return false;
}

ClaudeSelectionInfo GetClaudeSelectionInfo(RedactorWindow &window)
{
  ClaudeSelectionInfo info;
  auto *ed = window.GetEditor();
  if (!ed || ed->IsSpecialTab() || ed->review) return info;
  if (ed->file_target.filename.empty()) return info;

  info.has_file = true;
  info.file = ed->file_target.filename;

  BufferCurs from = ed->cursor_b;
  BufferCurs to = ed->cursor_a;
  if (from > to) std::swap(from, to);

  info.start_line = from.line;
  info.start_col = from.column;
  info.end_line = to.line;
  info.end_col = to.column;

  if (from != to) {
    info.text = ed->buffer.GetRange({from, to});
  }

  return info;
}


void RedactorWindow::SendAiEdit()
{
  auto *editor = this->GetEditor();
  std::string fn = editor ? editor->file_target.filename : "";
  std::string lang = "";
  LlmService &llm = this->app->llm_service;
  llm.Cancel(this->ai_edit.request_id);
  this->ai_edit.proposed_code.clear();
  this->ai_edit.show_diff_preview = false;
  this->ai_edit.is_generating = true;
  RedactorWindow *window = this;
  LlmReply reply = {
    .owner = this->lifeline.Watching(),
    .on_chunk = [window](const LlmChunk &chunk) {
      AiEditState &edit = window->ai_edit;
      if (chunk.id != edit.request_id || !chunk.success) return;
      edit.proposed_code += chunk.delta;
      if (chunk.is_done) {
        edit.is_generating = false;
        edit.show_diff_preview = true;
      }
    },
    .on_response = [window](const LlmResponse &resp) {
      AiEditState &edit = window->ai_edit;
      if (resp.id != edit.request_id) return;
      edit.request_id = 0;
      edit.is_generating = false;
      if (resp.success) {
        edit.proposed_code = resp.completion;
        edit.show_diff_preview = true;
      } else {
        window->error_view.Error("AI Edit Failed", resp.error.empty() ? "Model returned no output" : resp.error);
      }
    },
  };
  this->ai_edit.request_id = llm.RequestEdit(std::move(reply), this->ai_edit.input.buf, this->ai_edit.original_code, fn, lang);
  if (this->ai_edit.request_id == 0) {
    this->ai_edit.is_generating = false;
    this->error_view.Error("AI Edit Failed", "The AI assistant is off (Settings > AI Assistant)");
  }
}

void RedactorWindow::DismissAiEdit()
{
  this->app->llm_service.Cancel(this->ai_edit.request_id);
  this->ai_edit.request_id = 0;
  this->ai_edit.is_generating = false;
  this->ai_edit.open = false;
}
