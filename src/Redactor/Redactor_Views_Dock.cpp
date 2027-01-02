#pragma once
#include "TerminalTab.hpp"
#include "Button.hpp"
#include "Redactor_Views.hpp"
#include "Ext/UmkaHostApi.hpp"

#include "FileIcons.hpp"
#include "ContextMenu.hpp"
#include "DropdownMenu.hpp"
#include "ActionMenu.hpp"
#include "Popup.hpp"
#include "StatusBar.hpp"
#include "TabView.hpp"
#include "Terminal/TerminalUI.hpp"
#include "FileTree.hpp"
#include "DockTree.hpp"
#include "WebTabs.hpp"
#include <cmath>
#include <filesystem>
#include <string>
#include "Basics/Clipboard.hpp"

void MaximizeOrRestore(SDL_Window *window);

void RefreshMenuBar(RedactorWindow &window)
{
  CommandContext ctx(window);
  Keymap &keys = window.Keys();
  window.menu_bar.UpdateSections(BuildDefaultMenuBar(window.app->commands, keys, ctx, window.app->windows.size()));
  window.menu_bar.keymap_generation = keys.generation;
}

void UpdateTabDrag(RedactorWindow &window)
{
  window.tab_drag.drop_zones.clear();
  if (!window.tab_drag.pending) return;
  if (!window.focus.mouse_held) {
    window.tab_drag = {};
    return;
  }
  F32 dx = (F32)window.focus.mouse_x - window.tab_drag.start_x;
  F32 dy = (F32)window.focus.mouse_y - window.tab_drag.start_y;
  if (dx*dx + dy*dy > 25.0f) {
    window.tab_drag.dragging = true;
    window.tab_drag.pending = false;
    SDL_CaptureMouse(true);
  }
}

void PutTitleBar(RedactorWindow &window, UiBuilder &ui)
{
      ui.BeginRow();
        ui.SetID("titlebar");
        // HACK!!
        window.titlebar_hash = ui.current->hash;
        ui.SetBorder(0, 0x444444FF, 0, 0);
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetAlign(0.0f, 0.5f);
        ui.BeginRow();
          ui.SetPadding(0, 0);
          ui.BeginRow();
            ui.SetPadding(10, 0);
            ui.SetAlign(0.0f, 0.5f);
            ui.BeginRow();
              ui.SetPadding(5, 5);
              ui.MediaImage("img.logo", 24);
            ui.End();
          ui.End();
        ui.End();

        // Rebuilt only while a menu shows (its items' enabled state) or the
        // shortcuts changed, not every frame.
        if (window.menu_bar.sections.empty() || window.menu_bar.IsOpen() ||
            window.menu_bar.keymap_generation != window.Keys().generation) {
          RefreshMenuBar(window);
        }

        Rgba menu_text_c = window.app->hl.GetOr(window.app->hl.Map("ui.text"), {0xCCCCCCFF}).color;
        Rgba menu_hover_bg = 0x444444FF;

        for (int idx = 0; idx < (int)window.menu_bar.sections.size(); idx++) {
          auto &sec = window.menu_bar.sections[idx];
          bool is_active = (window.menu_bar.active_menu == idx);

          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("menu_bar_%s", sec.title.c_str()));
            sec.button_hash = ui.current->hash;
            if (FocusElement *fe = window.focus.Get(sec.button_hash)) {
              sec.button_x = fe->rect.x / window.scale;
              sec.button_y = (fe->rect.y + fe->rect.h) / window.scale;
            }
            ui.SetPointerCursor();
            ui.SetPadding(10, 7);
            ui.SetAlign(0.0f, 0.5f);

            bool hovered = ui.IsHovered();
            if (hovered || is_active) {
              ui.SetColor(menu_hover_bg);
            }
            ui.MediaText("font.ui", sec.title, menu_text_c);

            if (ui.IsClicked()) {
              if (is_active) {
                window.menu_bar.Close();
              } else {
                window.menu_bar.OpenMenu(idx, false);
              }
            } else if (hovered && window.menu_bar.IsOpen() && !is_active) {
              window.menu_bar.OpenMenu(idx, false);
            }
          ui.End();
        }

        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        ui.End();

#ifndef REDACTOR_WEB
        // Window controls: the page is the window in a browser, so there is
        // nothing to minimize, maximize or close.
        ui.BeginRow();
          ui.SetPadding(10, 10);
        ui.End();
        if (PutIconButton(ui, "img.icons.minimize", 21, "minimize", false, "Minimize")) {
          SDL_MinimizeWindow(window.sdl_window);
        }
        if (PutIconButton(ui, "img.icons.maximize", 21, "maximize", false, "Maximize")) {
          MaximizeOrRestore(window.sdl_window);
        }
        if (PutIconButton(ui, "img.icons.close", 21, "close", false, "Close")) {
          RequestCloseWindow(window);
        }
#endif
      ui.End();
}

void PutTabDragOverlay(RedactorWindow &window, UiBuilder &ui)
{
  if (!window.tab_drag.dragging) return;

  auto [out_w, out_h] = window.GetOutputSize();

  F32 phys_mx = (F32)window.focus.mouse_x;
  F32 phys_my = (F32)window.focus.mouse_y;
  bool mouse_in_window = phys_mx >= 0 && phys_mx < out_w && phys_my >= 0 && phys_my < out_h;

  window.tab_drag.drop_leaf_id = 0;
  window.tab_drag.drop_split_dir = DockSplitDirection::NONE;

  // Drop indicator line or dock split preview — only when mouse is within this window
  if (mouse_in_window) {
    // drop_zones accumulates entries from every pane's tab bar this frame
    // (each PutPaneTabBar call appends to the same vector), tagged with
    // which leaf they belong to. Scope to the pane actually under the
    // cursor before using them for anything — otherwise, e.g., reordering
    // tabs within a lower/right split pane computed its insertion
    // indicator from zone[0], which is whichever pane happened to be
    // rendered first (usually the top-left one), making the indicator
    // appear in the wrong pane's tab bar entirely.
    DockNode *hovered_leaf = window.dock.FindLeafAt(phys_mx, phys_my);
    std::vector<RedactorWindow::TabDropZone> zones_here;
    if (hovered_leaf) {
      for (auto &z : window.tab_drag.drop_zones) {
        if (z.leaf_id == hovered_leaf->id) zones_here.push_back(z);
      }
    }

    bool over_tabs = false;
    F32 tab_bar_y = 0;
    if (!zones_here.empty()) {
      FocusElement *first_tab = window.focus.Get(zones_here[0].hash);
      if (first_tab && phys_my >= first_tab->rect.y && phys_my <= first_tab->rect.y + first_tab->rect.h) {
        over_tabs = true;
        tab_bar_y = first_tab->rect.y;
      }
    }

    if (over_tabs) {
      int insert_pos = (int)zones_here.size();
      for (int z = 0; z < (int)zones_here.size(); z++) {
        if (phys_mx < zones_here[z].center_x) {
          insert_pos = z;
          break;
        }
      }

      F32 indicator_x = 0;
      if (insert_pos < (int)zones_here.size()) {
        FocusElement *target = window.focus.Get(zones_here[insert_pos].hash);
        indicator_x = target ? target->rect.x : zones_here[insert_pos].center_x;
      } else {
        FocusElement *last = window.focus.Get(zones_here.back().hash);
        indicator_x = last ? (last->rect.x + last->rect.w) : zones_here.back().center_x;
      }

      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        // The Y padding used to be a hardcoded "2" (top of the whole
        // window) regardless of which pane's tab bar this indicator was
        // for — harmless for the single top-left pane, but for any other
        // pane the indicator rendered at the top of the window instead
        // of over that pane's own tab row. Use the hovered pane's actual
        // tab bar position instead.
        ui.SetPadding(indicator_x / window.scale - 1, tab_bar_y / window.scale + 2);
        ui.BeginColumn();
          ui.SetDims(ui.DimPx(2), ui.DimPx(30));
          ui.SetColor(0x4488FFFF);
        ui.End();
      ui.End();
    } else {
      // Split drop zones
      DockNode *leaf = hovered_leaf;
      if (leaf) {
        Rect r = leaf->computed_rect;
        float edge_w = r.w * 0.2f;
        float edge_h = r.h * 0.2f;

        // Only the right and bottom edges create a split (the new pane
        // always appears to the right of / below the one you dragged
        // onto) — dragging near the left or top edge intentionally does
        // nothing here, rather than creating a split that pushes the
        // existing pane's content to the right/bottom.
        bool is_right = phys_mx > r.x + r.w - edge_w;
        bool is_bottom = phys_my > r.y + r.h - edge_h;

        if (is_right || is_bottom) {
          window.tab_drag.drop_leaf_id = leaf->id;
          Rect preview = r;
          if (is_right) {
             window.tab_drag.drop_split_dir = DockSplitDirection::HORIZONTAL;
             window.tab_drag.drop_split_first = false;
             preview.x += preview.w / 2;
             preview.w /= 2;
          } else if (is_bottom) {
             window.tab_drag.drop_split_dir = DockSplitDirection::VERTICAL;
             window.tab_drag.drop_split_first = false;
             preview.y += preview.h / 2;
             preview.h /= 2;
          }
          
          ui.BeginScreen();
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
            ui.SetPadding(preview.x / window.scale, preview.y / window.scale);
            ui.BeginColumn();
              ui.SetDims(ui.DimPx(preview.w / window.scale), ui.DimPx(preview.h / window.scale));
              ui.SetColor(0x4488FF66);
            ui.End();
          ui.End();
        }
      }
    }
  }

  // Floating tooltip near cursor
  if (mouse_in_window) {
    F32 tip_x = phys_mx / window.scale + 12;
    F32 tip_y = phys_my / window.scale + 12;
    F32 log_win_w = (F32)out_w / window.scale;
    F32 log_win_h = (F32)out_h / window.scale;
    if (tip_x > log_win_w - 100) tip_x = log_win_w - 100;
    if (tip_y > log_win_h - 30) tip_y = log_win_h - 30;

    ui.BeginScreen();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      ui.SetPadding(tip_x, tip_y);
      ui.BeginRow();
        ui.SetColor(0x333333EE);
        ui.SetBorder(0x666666FF);
        ui.SetPadding(6, 4);
        ui.MediaText("font.ui", window.tab_drag.title, 0xCCCCCCFF);
      ui.End();
    ui.End();
  }
}

void PutEditorArea(RedactorWindow &window, UiBuilder &ui)
{
          ui.BeginScreen();
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
              PutDockNode(window, ui, window.dock.root.get());
            ui.End();
            // Not over a web page: the buttons zoom the editor's text, and would cover the page.
            if (!window.app->embed && window.GetEditor() && !window.GetEditor()->IsSpecialTab() && !window.GetEditor()->Web() && !window.PaneTerminal()) {
              ui.BeginRow();
                ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
                ui.SetPadding(10, 10);
                ui.SetAlign(1.0f, 1.0f);
                ui.BeginRow();
                  // Its rect is the window's, for clicks: they're the buttons', not the text's.
                  // (Not "editor_": the window reads that prefix as a leaf id.)
                  ui.SetID("tool_buttons");
                  window.editor_tools_hash = ui.current->hash;
                  ui.SetColor(0x333333FF);
                  ui.SetBorder(0x444444FF);
                  if (window.GetEditor()->CanShowTable()) {
                    if (Button(ui, "Table View")) {
                      window.GetEditor()->ToggleTableView(window.res.pack);
                      window.app->editor_controller.LoadTableSettings(*window.GetEditor());
                    }
                  }
                  if (PutIconButton(ui, "img.icons.expand", 21, "expand", false, "Zoom In", true)) {
                    window.font_scale += 0.1;
                  }
                  if (PutIconButton(ui, "img.icons.collapse", 21, "collapse", false, "Zoom Out", true)) {
                    window.font_scale -= 0.1;
                  }
                  window.font_scale = Math::Clamp(window.font_scale, 0.25f, 4.0f);
                ui.End();
              ui.End();
            }
          ui.End();
}

// The terminal panel's tab bar: its height, and the one icon size in it.
static constexpr F32 TERM_BAR_H = 26;
static constexpr F32 TERM_BAR_ICON = 12;
// Where a window's own buttons go: the left on macOS, as its traffic lights.
#if defined(__APPLE__)
static constexpr bool WINDOW_BUTTONS_LEFT = true;
#else
static constexpr bool WINDOW_BUTTONS_LEFT = false;
#endif

void PutTerminalArea(RedactorWindow &window, UiBuilder &ui)
{
  if (window.layout.show_term) {
    // Terminal mode (--terminal): the panel is the whole window, and its tab
    // bar is the title bar (dragging, window buttons).
    bool standalone = window.app->terminal_only;
    ui.BeginColumn();
      ui.SetID("terminal_wrapper");
      if (!standalone) ui.SetBorder(0x444444FF, 0, 0, 0);
      ui.SetDims(ui.DimProp(1.0f), standalone ? ui.DimProp(1.0f) : ui.DimPx(window.layout.terminal_height));

      // Terminal Tab Bar
      ui.BeginRow();
        if (standalone) {
          ui.SetID("terminal_titlebar");
          window.titlebar_hash = ui.current->hash;
        }
        ui.SetDims(ui.DimProp(1.0f), ui.DimPx(TERM_BAR_H));
        ui.SetAlign(0, 0.5f);
        ui.SetColor(0x1E1E1EFF);
        ui.SetBorder(0, 0, 0x333333FF, 0);

        // Every button is one size, its icon centered in it: before, the
        // zoom buttons were 18px icons with 10px padding (taller than the
        // bar), the window buttons 12px, and "+" and "||" text.
        auto BarButton = [&](ConstCStr id, ConstCStr icon, ConstCStr tooltip, bool active = false) -> bool {
          bool clicked = false;
          ui.BeginRow();
            ui.SetID(id);
            if (tooltip) PutTooltip(ui, tooltip);
            ui.SetDims(ui.DimPx(TERM_BAR_H), ui.DimProp(1.0f));
            ui.SetAlign(0.5f, 0.5f);
            ui.SetPointerCursor();
            bool hovered = ui.IsHovered();
            if (active) ui.SetColor(0x007ACC66);
            else if (hovered) ui.SetColor(0x333333FF);
            Rgba color = (active || hovered) ? 0xFFFFFFFF : 0xAAAAAAFF;
            if (icon) {
              ui.MediaImage(icon, TERM_BAR_ICON, color);
            } else {
              // Split: a box divided in two, drawn as no icon has it
              ui.BeginRow();
                ui.SetInteractive(false);
                ui.SetDims(ui.DimPx(TERM_BAR_ICON), ui.DimPx(TERM_BAR_ICON - 2));
                ui.SetBorder(color);
                ui.SetAlign(0.5f, 0.5f);
                ui.BeginRow();
                  ui.SetInteractive(false);
                  ui.SetDims(ui.DimPx(1), ui.DimProp(1.0f));
                  ui.SetColor(color);
                ui.End();
              ui.End();
            }
            clicked = ui.IsClicked();
          ui.End();
          return clicked;
        };

        // The window's buttons in --terminal mode, with a divider between them
        // and the terminal's (the minimize reads like a zoom out). On macOS
        // they're at the left, in its order: close, minimize, maximize.
        auto WindowDivider = [&] {
          ui.BeginRow(); ui.SetDims(ui.DimPx(6), ui.DimAuto()); ui.End();
          ui.BeginRow();
            ui.SetInteractive(false);
            ui.SetDims(ui.DimPx(1), ui.DimPx(TERM_BAR_ICON + 4));
            ui.SetColor(0x444444FF);
          ui.End();
          ui.BeginRow(); ui.SetDims(ui.DimPx(6), ui.DimAuto()); ui.End();
        };
        auto WindowButtons = [&] {
          if (WINDOW_BUTTONS_LEFT) {
            if (BarButton("term_close_window", "img.icons.close", "Close Window")) RequestCloseWindow(window);
            if (BarButton("term_minimize", "img.icons.minimize", "Minimize")) SDL_MinimizeWindow(window.sdl_window);
            if (BarButton("term_maximize", "img.icons.maximize", "Maximize")) MaximizeOrRestore(window.sdl_window);
          } else {
            if (BarButton("term_minimize", "img.icons.minimize", "Minimize")) SDL_MinimizeWindow(window.sdl_window);
            if (BarButton("term_maximize", "img.icons.maximize", "Maximize")) MaximizeOrRestore(window.sdl_window);
            if (BarButton("term_close_window", "img.icons.close", "Close Window")) RequestCloseWindow(window);
          }
        };
        if (standalone && WINDOW_BUTTONS_LEFT) {
          WindowButtons();
          WindowDivider();
        }

        // Drag-to-reorder: while a tab is held, crossing a neighbouring tab's
        // midpoint swaps the two, so the tab follows the cursor (and a click
        // never moves anything).
        int &dragged = window.term_tab_drag;
        if (!window.focus.mouse_held || dragged >= (int)window.terminals.size()) dragged = -1;
        std::vector<F32> tab_centers(window.terminals.size(), -1.0f);  // -1: not laid out yet

        int tab_to_close = -1;
        for (size_t i = 0; i < window.terminals.size(); i++) {
          auto &term = window.terminals[i];
          bool is_active = (i == window.active_terminal_idx);
          bool is_split_other = (window.split_terminal && window.terminals.size() >= 2 &&
                                 ((window.active_terminal_idx == window.split_left_idx && i == window.split_right_idx) ||
                                  (window.active_terminal_idx == window.split_right_idx && i == window.split_left_idx)));
          std::string title = !term->m_vt.title.empty() ? term->m_vt.title : term->title;

          ui.BeginRow();
            ui.SetID((UZ)(0x7E80 + i));
            if (FocusElement *fe = window.focus.Get(ui.current->hash)) {
              tab_centers[i] = fe->rect.x + fe->rect.w * 0.5f;
            }
            ui.SetPointerCursor();
            ui.SetPadding(8, 0);
            ui.SetDims(ui.DimAuto(), ui.DimProp(1.0f));
            ui.SetAlign(0, 0.5f);
            if (is_active) {
              ui.SetColor(0x2D2D2DFF);
              ui.SetBorder(0, 0, 0x007ACCFF, 0);
            } else if (is_split_other) {
              ui.SetColor(0x252528FF);
              ui.SetBorder(0, 0, 0x666666FF, 0);
            } else if (ui.IsHovered()) {
              ui.SetColor(0x252526FF);
            }

            ui.MediaImage("img.icons.term", TERM_BAR_ICON, is_active ? 0xFFFFFFFF : 0x888888FF);
            ui.BeginRow(); ui.SetDims(ui.DimPx(4), ui.DimAuto()); ui.End();
            ui.MediaText("font.ui", title, is_active ? 0xFFFFFFFF : 0xAAAAAAFF);

            if (window.terminals.size() > 1) {
              ui.BeginRow(); ui.SetDims(ui.DimPx(6), ui.DimAuto()); ui.End();
              ui.BeginRow();
                ui.SetID((UZ)(0x8E80 + i));
                ui.SetPointerCursor();
                ui.SetPadding(2, 2);
                ui.SetAlign(0.5f, 0.5f);
                ui.MediaImage("img.icons.close", TERM_BAR_ICON - 2, ui.IsHovered() ? 0xFFFFFFFF : 0x777777FF);
                if (ui.IsClicked()) {
                  tab_to_close = (int)i;
                }
              ui.End();
            }

            if (ui.IsClicked()) {
              window.FocusTerminalIndex(i);
              dragged = (int)i;
            }
          ui.End();
        }

        if (tab_to_close != -1) {
          dragged = -1;
          window.CloseTerminal(tab_to_close);
        } else if (dragged >= 0) {
          F32 mx = (F32)window.focus.mouse_x;
          size_t from = (size_t)dragged;
          if (from + 1 < tab_centers.size() && tab_centers[from + 1] >= 0 && mx > tab_centers[from + 1]) {
            window.MoveTerminal(from, from + 1);
            dragged++;
          } else if (from > 0 && tab_centers[from - 1] >= 0 && mx < tab_centers[from - 1]) {
            window.MoveTerminal(from, from - 1);
            dragged--;
          }
        }

        // '+' button to add new terminal tab
        if (BarButton("new_term_tab", "img.icons.expand", "New Terminal")) {
          window.CreateTerminal();
        }

        // Spacer
        ui.BeginRow();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.End();

        // A --terminal window has no menu bar: its Settings are here.
        if (standalone && BarButton("term_settings", "img.icons.settings", "Settings (Ctrl+,)", window.terminal_settings_open)) {
          window.terminal_settings_open = !window.terminal_settings_open;
        }
        if (BarButton("term_split_btn", nullptr, "Split Terminal", window.split_terminal)) {
          window.ToggleSplitTerminal();
        }
        if (BarButton("term_zoom_in", "img.icons.expand", "Zoom In")) {
          window.terminal_font_scale = Math::Clamp(window.terminal_font_scale + 0.1f, 0.25f, 4.0f);
        }
        if (BarButton("term_zoom_out", "img.icons.collapse", "Zoom Out")) {
          window.terminal_font_scale = Math::Clamp(window.terminal_font_scale - 0.1f, 0.25f, 4.0f);
        }

        if (standalone) {
          if (!WINDOW_BUTTONS_LEFT) {
            WindowDivider();
            WindowButtons();
          }
        } else if (BarButton("close_term_dock", "img.icons.close", "Close Panel")) {
          window.layout.show_term = false;
          if (window.GetEditor()) window.GetEditor()->is_focused = true;
        }
      ui.End();

      // Terminal Body
      ui.BeginRow();
        ui.SetPadding(6, 6);
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        if (standalone && window.terminal_settings_open) {
          // In place of the terminals, which keep running.
          ui.BeginColumn();
            ui.SetID("terminal_settings");
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
            window.settings_view.Draw(window, ui, true);
          ui.End();
        } else if (!window.split_terminal || window.terminals.size() < 2) {
          ui.BeginRow();
            ui.SetID("term");
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          ui.End();
        } else {
          // Left pane
          ui.BeginRow();
            ui.SetID("term");
            ui.SetDims(ui.DimProp(0.5f), ui.DimProp(1.0f));
          ui.End();
          // Split divider
          ui.BeginRow();
            ui.SetDims(ui.DimPx(2), ui.DimProp(1.0f));
            ui.SetColor(0x333333FF);
          ui.End();
          // Right pane
          ui.BeginRow();
            ui.SetID("term_split");
            ui.SetDims(ui.DimProp(0.5f), ui.DimProp(1.0f));
          ui.End();
        }
      ui.End();
    ui.End();
  }
}

void PutAccessoryBar(RedactorWindow &window, UiBuilder &ui)
{
  if (!window.show_accessory_bar) return;

  ui.BeginRow();
    ui.SetID("accessory_bar");
    ui.SetDims(ui.DimProp(1.0f), ui.DimPx(34));
    ui.SetColor(0x1E1E24FF);
    ui.SetBorder(0x3A3A42FF);
    ui.SetPadding(4, 2);
    ui.SetAlign(0.0f, 0.5f);

    auto KeyBtn = [&](const char *id, const char *label, bool active, auto on_click) {
      ui.BeginRow();
        ui.SetID(id);
        ui.SetDims(ui.DimAuto(), ui.DimProp(1.0f));
        ui.SetPadding(8, 2);
        ui.SetPointerCursor();
        ui.SetAlign(0.5f, 0.5f);
        if (active) {
          ui.SetColor(0x3B82F6FF);
        } else if (ui.IsHovered()) {
          ui.SetColor(0x32323DFF);
        } else {
          ui.SetColor(0x282830FF);
        }
        ui.SetBorder(0x40404FFF);
        ui.MediaText("font.ui.small", label, active ? 0xFFFFFFFF : 0xDDDDDDFF);
        if (ui.IsClicked()) {
          on_click();
        }
      ui.End();
      ui.InsertGap(3, 0);
    };

    // ESC
    KeyBtn("acc_esc", "ESC", false, [&]() {
      window.HandleAccessoryKey(SDLK_ESCAPE);
    });

    // TAB
    KeyBtn("acc_tab", "TAB", false, [&]() {
      window.HandleAccessoryKey(SDLK_TAB);
    });

    // CTRL (latching)
    KeyBtn("acc_ctrl", "CTRL", window.accessory_ctrl_latched, [&]() {
      window.accessory_ctrl_latched = !window.accessory_ctrl_latched;
    });

    // ALT (latching)
    KeyBtn("acc_alt", "ALT", window.accessory_alt_latched, [&]() {
      window.accessory_alt_latched = !window.accessory_alt_latched;
    });

    // Brackets and punctuation
    const char *symbols[] = { "{", "}", "[", "]", "(", ")", "/", "\\", "|", "~", ":", ";", "\"", "'", "=" };
    for (const char *sym : symbols) {
      std::string btn_id = std::string("acc_sym_") + sym;
      KeyBtn(btn_id.c_str(), sym, false, [&, sym]() {
        window.HandleAccessoryKey(SDLK_UNKNOWN, sym);
      });
    }

    // Navigation: SEL keeps Shift on so the keys below extend the selection
    KeyBtn("acc_sel", "SEL", window.accessory_shift_sticky, [&]() {
      window.accessory_shift_sticky = !window.accessory_shift_sticky;
    });
    KeyBtn("acc_home", "HOME", false, [&]() {
      window.HandleAccessoryKey(SDLK_HOME);
    });
    KeyBtn("acc_pgup", "PGUP", false, [&]() {
      window.HandleAccessoryKey(SDLK_PAGEUP);
    });
    KeyBtn("acc_pgdn", "PGDN", false, [&]() {
      window.HandleAccessoryKey(SDLK_PAGEDOWN);
    });
    KeyBtn("acc_end", "END", false, [&]() {
      window.HandleAccessoryKey(SDLK_END);
    });

    // Directional arrows
    KeyBtn("acc_left", "<", false, [&]() {
      window.HandleAccessoryKey(SDLK_LEFT);
    });
    KeyBtn("acc_down", "v", false, [&]() {
      window.HandleAccessoryKey(SDLK_DOWN);
    });
    KeyBtn("acc_up", "^", false, [&]() {
      window.HandleAccessoryKey(SDLK_UP);
    });
    KeyBtn("acc_right", ">", false, [&]() {
      window.HandleAccessoryKey(SDLK_RIGHT);
    });

    // Keyboard toggle button
    KeyBtn("acc_kbd", "KBD", false, [&]() {
      if (SDL_TextInputActive(window.sdl_window)) {
        SDL_StopTextInput(window.sdl_window);
      } else {
        SDL_StartTextInput(window.sdl_window);
      }
    });

  ui.End();
}

void PutStatusBar(RedactorWindow &window, UiBuilder &ui)
{
  bool has_editor = window.GetEditor() && !window.GetEditor()->IsSpecialTab();
  auto plugin_items = ScriptHost::GetStatusBarItems();
  if (!has_editor && plugin_items.empty()) return;

  StatusBar status_bar(ui);

  if (has_editor) {
    auto *editor = window.GetEditor();

            // Remote Connection Badge
            if (window.app && window.app->remote_client) {
              auto r_state = window.app->remote_client->GetState();
              switch (r_state) {
              case RemoteConnectionState::Connected:
                status_bar.Add("🌐 Remote: Connected");
                break;
              case RemoteConnectionState::Connecting:
                status_bar.Add("🔄 Remote: Connecting…");
                break;
              case RemoteConnectionState::Reconnecting:
                status_bar.Add("⚠️ Remote: Reconnecting…");
                break;
              case RemoteConnectionState::Failed:
                status_bar.Add("❌ Remote: Failed");
                break;
              case RemoteConnectionState::Disconnected:
                status_bar.Add("⭕ Remote: Disconnected");
                break;
              }
            }

            // Vim Mode Badge
            if (editor->vim_mode) {
              if (editor->vim_state.mode == VimMode::COMMAND) {
                status_bar.Add(TempStringBuf::Fmt("%c%s", editor->vim_state.command_prefix, editor->vim_state.command_buffer.c_str()));
              } else {
                status_bar.Add(TempStringBuf::Fmt("-- %s --", editor->vim_state.GetModeString()));
              }
            }

            // The start of a shortcut sequence, waiting for the rest: "Ctrl+K ..."
            if (!window.keymap.pending.empty()) {
              status_bar.Add(FormatKeySequence(window.keymap.pending) + " \xe2\x80\xa6");
            }

            // Current git branch
            if (window.git.info.is_repo && !window.git.info.current_branch.empty()) {
              status_bar.Add(window.git.info.current_branch);
            }

            std::string pr_status = window.pr_view.StatusText();
            if (!pr_status.empty()) status_bar.Add(pr_status);

            // Zoom indicator when non-default zoom is active (click to reset)
            if (std::abs(window.font_scale - 1.0f) > 0.01f) {
              if (status_bar.AddButton("status_zoom_editor", TempStringBuf::Fmt("Zoom: %d%%", (int)std::lround(window.font_scale * 100.0f)).c_str())) {
                window.ZoomResetTarget("editor");
              }
            }
            if (window.layout.show_term && std::abs(window.terminal_font_scale - 1.0f) > 0.01f) {
              if (status_bar.AddButton("status_zoom_term", TempStringBuf::Fmt("Term: %d%%", (int)std::lround(window.terminal_font_scale * 100.0f)).c_str())) {
                window.ZoomResetTarget("terminal");
              }
            }
            // Sidebar zoom lives here, not in each view's header: - / level (click to reset) / +
            if (window.layout.show_sidebar_panel) {
              F32 sb_zoom = window.GetSidebarZoom(window.sidebar_view);
              if (status_bar.AddButton("status_zoom_sidebar_out", "-")) window.ZoomOutTarget("sidebar");
              if (status_bar.AddButton("status_zoom_sidebar", TempStringBuf::Fmt("Sidebar: %d%%", (int)std::lround(sb_zoom * 100.0f)).c_str())) {
                window.ZoomResetTarget("sidebar");
              }
              if (status_bar.AddButton("status_zoom_sidebar_in", "+")) window.ZoomInTarget("sidebar");
            }

            if (ImageView *image = editor->Image()) {
              ImageView &iv = *image;
              if (iv.loaded) {
                status_bar.Add(TempStringBuf::Fmt("%dx%d px", (int)iv.image_w, (int)iv.image_h).data);
                std::string zoom_str = TempStringBuf::Fmt("Zoom: %.0f%%%s", iv.zoom * 100.0f, iv.fit_mode ? " (Fit)" : "").data;
                if (status_bar.AddButton("status_image_zoom", zoom_str)) {
                  if (iv.fit_mode) {
                    iv.SetZoom100();
                  } else {
                    iv.SetFitMode(true);
                  }
                }
                if (iv.file_size > 0) {
                  std::string sz;
                  if (iv.file_size < 1024) sz = std::to_string(iv.file_size) + " B";
                  else if (iv.file_size < 1024 * 1024) sz = TempStringBuf::Fmt("%.1f KB", iv.file_size / 1024.0f).data;
                  else sz = TempStringBuf::Fmt("%.2f MB", iv.file_size / (1024.0f * 1024.0f)).data;
                  status_bar.Add(sz);
                }
                status_bar.Add("Image");
              } else if (!iv.error_msg.empty()) {
                status_bar.Add("Image: " + iv.error_msg);
              }
            } else if (HexView *hex = editor->Hex()) {
              status_bar.Add(hex->loaded ? hex->StatusText() : hex->error_msg);
              status_bar.Add("Hex");
            } else if (WebPageView *web = editor->Web()) {
              status_bar.Add(web->loading ? "Loading..." : "Web");
            } else if (TerminalViewOf(editor)) {
              status_bar.Add("Terminal");
            } else {
              // Dirty status
              if (editor->is_dirty) {
                status_bar.Add("● Unsaved");
              } else {
                status_bar.Add("Saved");
              }

              // Line Endings
              switch (editor->doc_info.line_ending) {
              case DocLineEndings::CR: status_bar.Add("CR"); break;
              case DocLineEndings::CRLF: status_bar.Add("CRLF"); break;
              case DocLineEndings::LF: status_bar.Add("LF"); break;
              case DocLineEndings::UNKNOWN: status_bar.Add("UNK"); break;
              }

              // Indentation
              switch (editor->doc_info.indent_style) {
              case DocIndentStyle::TABS:
                status_bar.Add("Tabs");
                break;
              case DocIndentStyle::SPACES:
                status_bar.Add(TempStringBuf::Fmt("Spaces: %u", editor->doc_info.indent_size));
                break;
              case DocIndentStyle::UNKNOWN:
                status_bar.Add("Unknown Indent");
                break;
              }

              // Cursor & Selection Info
              char sel_buf[64] = "";
              if (editor->cursor_a.line != editor->cursor_b.line || editor->cursor_a.column != editor->cursor_b.column) {
                BufferRange range = editor->buffer.NormalizeRange({editor->cursor_b, editor->cursor_a});
                if (range.from.line == range.to.line) {
                  snprintf(sel_buf, sizeof(sel_buf), " (%d sel)", range.to.column - range.from.column);
                } else {
                  snprintf(sel_buf, sizeof(sel_buf), " (%d lines sel)", range.to.line - range.from.line + 1);
                }
              }

              // Diagnostics Summary
              if (auto *diags = editor->GetDiagnostics(); diags && !diags->empty()) {
                int error_count = 0;
                int warning_count = 0;
                for (const auto &diag : *diags) {
                  if (diag.severity == 1) error_count++;
                  else if (diag.severity == 2) warning_count++;
                }
                if (error_count > 0 || warning_count > 0) {
                  std::string diag_str;
                  if (error_count > 0) diag_str += TempStringBuf::Fmt("✕ %d ", error_count).c_str();
                  if (warning_count > 0) diag_str += TempStringBuf::Fmt("⚠ %d", warning_count).c_str();
                  status_bar.Add(diag_str);
                }
              }

              // The file's language server, whether it's working yet, and what
              // it reports doing (indexing...).
              if (auto *lsp = editor->GetLSP()) {
                std::string state = lsp->json_rpc.HasExited() ? " (stopped)"
                                    : lsp->state != LspState::INIT_DONE ? " (starting)"
                                    : !lsp->progress.empty() ? " (" + LspProgressText(lsp->progress.front()) + ")"
                                    : "";
                status_bar.Add(lsp->name + state);
              }

              status_bar.Add(TempStringBuf::Fmt("Ln %u/%u, Col %u%s",
                (unsigned)(editor->cursor_a.line + 1),
                (unsigned)editor->buffer.lines.size(),
                (unsigned)(editor->cursor_a.column + 1),
                sel_buf));

              // Current-line blame. Only meaningful when the buffer matches
              // what's on disk — line numbers in a dirty buffer don't line up
              // with `git blame`'s view of the file, so skip it while dirty
              // (and force a re-blame once it's saved again).
              if (editor->file_target.is_file && !editor->is_diff) {
                if (editor->is_dirty) {
                  window.git.blame_was_dirty = true;
                } else {
                  std::error_code ec;
                  std::string abs_path = std::filesystem::absolute(editor->file_target.filename, ec).string();
                  if (abs_path != window.git.blame_path || window.git.blame_was_dirty) {
                    window.git.blame.clear();
                    if (auto repo = GitService::DetectRepo(std::filesystem::path(abs_path).parent_path().string())) {
                      std::string rel = std::filesystem::relative(abs_path, *repo, ec).string();
                      window.git.blame = GitService::GetBlame(*repo, rel);
                    }
                    window.git.blame_path = abs_path;
                    window.git.blame_was_dirty = false;
                  }

                  int line = editor->cursor_a.line;
                  if (line >= 0 && line < (int)window.git.blame.size()) {
                    const auto &bl = window.git.blame[line];
                    if (bl.uncommitted) {
                      status_bar.Add("Uncommitted change");
                    } else if (!bl.hash.empty()) {
                      std::string summary = bl.summary;
                      if (summary.size() > 50) summary = summary.substr(0, 47) + "...";
                      status_bar.Add(bl.short_hash + " " + bl.author + ": " + summary);
                    }
                  }
                }
              }
            }
          }

  for (const auto &item : plugin_items) {
    if (!item.command_id.empty()) {
      if (status_bar.AddButton("status_plugin_" + item.id, item.text)) {
        if (window.app) {
          window.app->ext_host.ExecuteCommand(item.command_id);
        }
      }
    } else {
      status_bar.Add(item.text);
    }
  }
}


static void PutPaneTabBar(RedactorWindow &window, UiBuilder &ui, DockNode *leaf)
{
  if (!leaf) return;

  ui.BeginRow();
    // This row never had its own ID: UiBuilder::SetID resets the hash
    // chain to the global seed when a parent's hash is 0 (its "no ID set
    // here" sentinel), which this row's is, since nothing called SetID
    // on it. TabView's own SetID("tab_view") right below inherits that
    // reset — meaning every pane's tab bar hashed identically regardless
    // of which leaf it belonged to, so every tab's select/close/drag
    // FocusElements from every pane collided in the same map slots.
    // Whichever pane rendered last each frame silently won: its rect
    // was what any of the colliding hashes actually pointed at, so only
    // that one pane's tabs (typically the last split created) were ever
    // truly clickable — closing, reordering, and dragging in any other
    // pane looked like it wasn't working, or acted on the wrong pane.
    ui.SetID("pane_tab_bar_" + std::to_string(leaf->id));
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetAlign(0.0f, 0.5f);

    ui.SetBorder(0, 0x444444FF, 0, 0x444444FF);

    TabView tab_view{ui, &window.app->hl};

    int active_editor_index = leaf->editor_index;
    IZ tab_closed = -1;

    for (int tab_pos = 0; tab_pos < (int)leaf->tabs.size(); tab_pos++) {
      int editor_index = leaf->tabs[tab_pos];
      if (editor_index < 0 || editor_index >= (int)window.app->editor_controller.editors.size()) continue;
      auto &editor = window.app->editor_controller.editors[editor_index];

      std::string title = "<scratch>";
      FileIconInfo icon_info = {"img.icons.open_empty", 0xAAAAAAFF};
      if (editor->is_home) {
        title = "Home";
        icon_info = {"img.logo", 0xFFFFFFFF};
      } else if (editor->is_settings) {
        title = "Settings";
        icon_info = {"img.icons.settings", 0xFFFFFFFF};
      } else if (editor->is_keybindings) {
        title = "Keybindings";
        icon_info = {"img.icons.expand", 0xFFFFFFFF};
      } else if (editor->is_roadmap) {
        title = "Roadmap";
        icon_info = {"img.icons.expand", 0x7AA2F7FF};
      } else if (WebPageView *web = editor->Web()) {
        title = web->TabTitle();
        if (title.size() > 40) title = title.substr(0, 37) + "...";
        icon_info = {"img.icons.search", 0x7AA2F7FF};
      } else if (TerminalView *terminal = TerminalViewOf(editor.get())) {
        title = TerminalTabTitle(*terminal);
        icon_info = {"img.icons.term", 0xFFFFFFFF};
      } else if (editor->review) {
        title = FS::GetFileName(editor->review->target_path) + " (review)";
        icon_info = {"img.icons.git", 0x28A745FF};
      } else if (editor->is_diff) {
        title = editor->file_target.filename;
        icon_info = {"img.icons.git", 0x88CCFFFF};
      } else if (editor->file_target.is_file) {
        title = FS::GetFileName(editor->file_target.filename);
        icon_info = GetFileIcon(title, false, false);
      } else if (!editor->file_target.filename.empty()) {
        title = editor->file_target.filename;
      }
      if (editor->is_dirty) {
        title += "*";
      }

      bool is_selected = (editor_index == active_editor_index);
      auto action = tab_view.Put(title, is_selected, icon_info.icon_id, icon_info.color);

      window.RegisterContextZone({.zone = RedactorWindow::ContextZone::TAB, .hash = tab_view.last_hash, .exact = true,
                                  .leaf_id = leaf->id, .tab_pos = tab_pos});

      // Record drop zone for drag reordering
      FocusElement *fe = window.focus.Get(tab_view.last_hash);
      if (fe) {
        F32 cx = fe->rect.x + fe->rect.w * 0.5f;
        window.tab_drag.drop_zones.push_back({editor_index, cx, tab_view.last_hash, leaf->id});
      }

      switch (action) {
        case TabView::Action::SELECT:
          if (!window.tab_drag.dragging) {
            window.dock.SelectTab(leaf->id, tab_pos);
          }
          break;
        case TabView::Action::CLOSE:
          if (!window.tab_drag.dragging) {
            tab_closed = tab_pos;
          }
          break;
        case TabView::Action::DRAG_BEGIN:
          if (!window.tab_drag.dragging && !window.tab_drag.pending) {
            window.tab_drag.pending = true;
            window.tab_drag.editor_index = editor_index;
            window.tab_drag.source_position = tab_pos;
            window.tab_drag.source_leaf_id = leaf->id;
            window.tab_drag.start_x = (F32)window.focus.mouse_x;
            window.tab_drag.start_y = (F32)window.focus.mouse_y;
            window.tab_drag.title = title;
          }
          break;
        default:
          break;
      }
    }

    if (tab_closed != -1) {
      // Goes through the same dirty-check + cross-leaf-reference-aware
      // path as Ctrl+W and the context menu's "Close" — calling
      // window.dock.CloseTab directly here (as before) silently discarded
      // unsaved changes and leaked the Editor forever if this was the
      // last tab open on it.
      CloseTab(window, leaf->id, (size_t)tab_closed);
    }
  ui.End();
}

// Above a tab whose file changed on disk under its unsaved changes, or went
// away (see Editor::CheckDisk): what happened, and what to do about it.
static void PutDiskNotice(RedactorWindow &window, UiBuilder &ui, Editor &editor, U64 leaf_id)
{
  bool deleted = editor.disk_notice == Editor::DiskNotice::DELETED;
  ui.BeginRow();
    ui.SetID("disk_notice_" + std::to_string(leaf_id));
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetAlign(0.0f, 0.5f);
    ui.SetPadding(8, 4);
    ui.SetColor(0x4A3A12FF);
    ui.SetBorder(0, 0x7A6020FF, 0, 0);
    ui.MediaText("font.ui", deleted ? "Deleted on disk. Saving creates it again." : "Changed on disk.", 0xF0E0A0FF);
    ui.InsertGap(12, 0);
    if (deleted) {
      if (Button(ui, "Dismiss")) editor.KeepMine();
    } else {
      if (Button(ui, "Reload (discard mine)")) editor.ReloadFromFile();
      ui.InsertGap(6, 0);
      if (Button(ui, "Keep mine")) editor.KeepMine();
      ui.InsertGap(6, 0);
      if (Button(ui, "Compare")) OpenDiskDiff(window, editor);
    }
  ui.End();
}

void PutDockNode(RedactorWindow &window, UiBuilder &ui, DockNode *node)
{
  if (!node) return;

  if (node->IsLeaf()) {
    std::string full_leaf_id = "leaf_" + std::to_string(node->id);
    ui.BeginColumn();
      ui.SetID(full_leaf_id);
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      
      if (!window.app->embed) PutPaneTabBar(window, ui, node);
      Editor *shown = window.app->editor_controller.GetEditorAt(node->editor_index);
      if (shown && shown->disk_notice != Editor::DiskNotice::NONE) PutDiskNotice(window, ui, *shown, node->id);
      
      std::string leaf_id = "editor_" + std::to_string(node->id);
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        
        ui.BeginColumn();
          // Fills the row; the editor (or view) column inside sizes itself
          // as a fraction of this, so an auto-sized wrapper collapses it to 0x0.
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          // The view's own size (the home pane's wide button row) must not
          // push the other pane of a split down to a sliver.
          ui.IgnoreContentSize();
          int ei = node->editor_index;
          Editor *editor = window.app->editor_controller.GetEditorAt(ei);
          if (!editor || (editor->is_home)) {
            window.home_view.Draw(window, ui);
          } else if (editor->is_settings) {
            window.settings_view.Draw(window, ui);
          } else if (editor->is_keybindings) {
            window.keybindings_view.Draw(window, ui);
          } else if (editor->is_roadmap) {
            PutRoadmapTabView(window, ui);
          } else if (editor->is_extension_detail) {
            // Rendered, not an editor: no leaf_id element, so the (empty,
            // read-only) Editor behind the tab is never laid out or drawn.
            F32 width = node->computed_rect.w > 0 ? node->computed_rect.w / window.scale : 800.0f;
            window.extension_view.Draw(window, ui, *editor, width);
          } else if (editor->Web()) {
            // The address bar, then the page, which the editor draws like a normal one.
            ui.BeginColumn();
              ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
              PutWebToolbar(window, ui, *editor);
              ui.BeginColumn();
                ui.SetID(leaf_id);
                ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
                ui.SetColor(0xFFFFFFFF);
              ui.End();
            ui.End();
          } else {
            // Normal editor
            ui.BeginColumn();
              ui.SetID(leaf_id);
              ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
              ui.SetColor(ExactColor{window.app->hl.GetOr(window.app->hl.Map("editor.background"), {0x222222FF}).color});
            ui.End();
          }
        ui.End();

        // No minimap for tabular data (CSV files, SQL results): it is a wall of grey bars there.
        if (editor && !editor->IsSpecialTab() && !editor->CanShowTable() && editor->HasTextContent() && window.minimap.show) {
          std::string minimap_id = "minimap_" + std::to_string(node->id);
          ui.BeginColumn();
            ui.SetID(minimap_id);
            ui.SetDims(ui.DimPx(80), ui.DimProp(1.0f));
            ui.SetColor(ExactColor{window.app->hl.GetOr(window.app->hl.Map("editor.background"), {0x222222FF}).color});
          ui.End();
        }
      ui.End();
    ui.End();
    return;
  }

  if (node->split == DockSplitDirection::HORIZONTAL) {
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

      ui.BeginRow();
        ui.SetDims(ui.DimProp(node->ratio), ui.DimProp(1.0f));
        ui.IgnoreContentSize();
        PutDockNode(window, ui, node->first.get());
      ui.End();

      // Divider
      std::string div_id = "divider_" + std::to_string(node->id);
      ui.BeginRow();
        ui.SetID(div_id);
        ui.SetDims(ui.DimPx(4), ui.DimProp(1.0f));
        ui.SetColor(0x444444FF);
      ui.End();

      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f - node->ratio), ui.DimProp(1.0f));
        ui.IgnoreContentSize();
        PutDockNode(window, ui, node->second.get());
      ui.End();
    ui.End();
  } else if (node->split == DockSplitDirection::VERTICAL) {
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(node->ratio));
        ui.IgnoreContentSize();
        PutDockNode(window, ui, node->first.get());
      ui.End();

      // Divider
      std::string div_id = "divider_" + std::to_string(node->id);
      ui.BeginColumn();
        ui.SetID(div_id);
        ui.SetDims(ui.DimProp(1.0f), ui.DimPx(4));
        ui.SetColor(0x444444FF);
      ui.End();

      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f - node->ratio));
        ui.IgnoreContentSize();
        PutDockNode(window, ui, node->second.get());
      ui.End();
    ui.End();
  }
}



