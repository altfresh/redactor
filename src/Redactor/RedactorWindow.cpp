#include "TerminalTab.hpp"
#include "RedactorWindow.hpp"
#include "Gfx/FontFallback.hpp"
#include "UI/PixelScale.hpp"
#include "Basics/Paths.hpp"
#include "RedactorApp.hpp"
#include "Ext/TreeSitterExtension.hpp"
#include "Redactor/RegisterBuiltinCommands.hpp"
#include "Basics/TempStringBuf.hpp"
#include "Redactor/ActionMenu.hpp"
#include "Redactor/ContextMenu.hpp"
#include "Redactor/Popup.hpp"
#include "Redactor_Views.hpp"
#include "Redactor/StatusBar.hpp"
#include "Redactor/TabView.hpp"
#include "SDL3/SDL_dialog.h"
#include "Doctor/Doctor.hpp"
#include "Basics/FS.hpp"
#include "UI/Builder.hpp"
#include "UI/Layout.hpp"
#include "Button.hpp"
#include "Basics/RefCnt.hpp"
#include "TextEngine/Minimap.hpp"
#include "Basics/StringSearch.hpp"
#include "TextEngine/Diff.hpp"
#include "TextEngine/DiffVis.hpp"
#include <tuple>
#include <string_view>
#include <set>
#include <algorithm>

// Use AssertSDL from RedactorApp.cpp (in same amalgam)
namespace RedactorApp_ns {
  extern void AssertSDL(bool test, const char *message);
}
using RedactorApp_ns::AssertSDL;



struct TooltipReg { U64 hash; ConstCStr text; };
static std::vector<TooltipReg> s_tooltip_regs;



void RedactorWindow::SelectMatch(IZ index, bool center_scroll)
{
  auto *editor = this->GetEditor();
  if (!editor || index < 0 || index >= (IZ)this->search.matches.size()) return;
  auto m = this->search.matches[index];
  // Replacing writes at every cursor, so the match must be the only one.
  editor->extra_cursors.clear();
  editor->cursor_b = m.from;
  editor->cursor_a = m.to;
  if (center_scroll) editor->CenterScrollToCursor();
}

// The find bar's query, compiled with its toggles.
static auto _SearchMatcher(const RedactorWindow &window) -> SearchMatcher
{
  return SearchMatcher(window.search.buf.buf, {window.search.match_case, window.search.whole_word, window.search.use_regex});
}

// The buffer's lines joined with '\n', so a match can run over line breaks,
// and where each line starts in it.
struct SearchText
{
  std::string text;
  std::vector<size_t> line_starts;

  explicit SearchText(const Buffer &buffer)
  {
    for (const BufferLine &line : buffer.lines) {
      if (!line_starts.empty()) text += '\n';
      line_starts.push_back(text.size());
      text += line.data;
    }
  }
  auto Offset(BufferCurs cursor) const -> size_t { return line_starts[cursor.line] + cursor.column; }
  auto Cursor(size_t offset) const -> BufferCurs
  {
    size_t line = std::upper_bound(line_starts.begin(), line_starts.end(), offset) - line_starts.begin() - 1;
    return { (int)line, (int)(offset - line_starts[line]) };
  }
};

void RedactorWindow::UpdateSearchMatches(bool select_first)
{
  this->search.matches.clear();
  this->search.matches_buffer = nullptr;
  this->search.matches_revision = 0;
  this->search.match_index = 0;
  this->search.error.clear();
  this->search.timed_out = false;

  auto *editor = this->GetEditor();
  if (!editor || this->search.buf.buf.empty()) return;
  this->search.matches_buffer = &editor->buffer;
  this->search.matches_revision = editor->buffer.revision;

  SearchMatcher matcher = _SearchMatcher(*this);
  this->search.error = matcher.Error();
  if (!matcher.Ok()) return;

  SearchText all(editor->buffer);
  for (auto &[pos, len] : matcher.FindAll(all.text, true)) {
    this->search.matches.push_back({ all.Cursor(pos), all.Cursor(pos + len) });
  }
  this->search.timed_out = matcher.TimedOut();

  if (select_first && !this->search.matches.empty()) {
    this->SelectMatch(0);
  }
}

// The matches were found in another text than the editor shows now (an edit,
// an undo, a reload, another tab). Find them again, without moving the
// cursor; the current match becomes the first one at or after it.
bool RedactorWindow::RefreshSearchMatches()
{
  auto *editor = this->GetEditor();
  if (!editor || this->search.buf.buf.empty()) return false;
  if (this->search.matches_buffer == &editor->buffer && this->search.matches_revision == editor->buffer.revision) return false;
  this->UpdateSearchMatches(false);
  BufferCurs at = std::min(editor->cursor_a, editor->cursor_b);
  for (IZ i = 0; i < (IZ)this->search.matches.size(); i++) {
    if (!(this->search.matches[i].from < at)) { this->search.match_index = i; break; }
  }
  return true;
}

void RedactorWindow::SearchNextMatch()
{
  this->RefreshSearchMatches();
  if (this->search.matches.empty()) return;
  this->search.match_index = (this->search.match_index + 1) % this->search.matches.size();
  this->SelectMatch(this->search.match_index);
}

void RedactorWindow::SearchPrevMatch()
{
  this->RefreshSearchMatches();
  if (this->search.matches.empty()) return;
  if (this->search.match_index == 0) {
    this->search.match_index = this->search.matches.size() - 1;
  } else {
    this->search.match_index--;
  }
  this->SelectMatch(this->search.match_index);
}

// What the match `index` is replaced with: the replace box's text, with a
// regex match's groups filled in. Read from `all`, the text as it is now.
static auto _SearchReplacement(const RedactorWindow &window, const SearchMatcher &matcher, const SearchText &all, IZ index) -> std::string
{
  return matcher.Expand(all.text, all.Offset(window.search.matches[index].from), window.search.replace_buf.buf);
}

void RedactorWindow::ReplaceCurrentMatch()
{
  this->RefreshSearchMatches();
  auto *editor = this->GetEditor();
  if (!editor || this->search.matches.empty() || this->search.match_index >= (IZ)this->search.matches.size()) return;

  SearchText all(editor->buffer);
  // An empty match (^, $) is replaced by an insertion; the next match must then
  // be past it, or the same position would be found again.
  bool was_empty = !(this->search.matches[this->search.match_index].from < this->search.matches[this->search.match_index].to);
  std::string replacement = _SearchReplacement(*this, _SearchMatcher(*this), all, this->search.match_index);
  this->SelectMatch(this->search.match_index);
  editor->action_log.NewBatch();
  editor->Insert(replacement);
  // On to the next match after what was put in, not one inside it.
  BufferCurs after = editor->cursor_a;
  this->UpdateSearchMatches(false);
  if (this->search.matches.empty()) return;
  IZ next = 0;
  for (IZ i = 0; i < (IZ)this->search.matches.size(); i++) {
    if (was_empty ? after < this->search.matches[i].from : !(this->search.matches[i].from < after)) { next = i; break; }
  }
  this->search.match_index = next;
  this->SelectMatch(next);
}

void RedactorWindow::ReplaceAllMatches()
{
  this->RefreshSearchMatches();
  auto *editor = this->GetEditor();
  if (!editor || this->search.matches.empty()) return;

  // Every replacement is worked out from the text as it is before the first
  // edit moves anything.
  SearchMatcher matcher = _SearchMatcher(*this);
  SearchText all(editor->buffer);
  std::vector<std::string> replacements;
  for (IZ i = 0; i < (IZ)this->search.matches.size(); i++) {
    replacements.push_back(_SearchReplacement(*this, matcher, all, i));
  }
  editor->action_log.NewBatch();
  for (int i = (int)this->search.matches.size() - 1; i >= 0; --i) {
    this->SelectMatch(i, false);
    editor->Insert(replacements[i]);
  }
  this->UpdateSearchMatches();
}

void RedactorWindow::ShowFind(bool replace)
{
  // Find again while typing in the find box: close it.
  if (!replace && search.show && search.buf.focused) {
    search.show = false;
    search.buf.focused = false;
    search.replace_buf.focused = false;
    search.replace_mode = false;
    return;
  }
  search.show = true;
  search.replace_mode = replace;
  search.buf.focused = true;
  search.replace_buf.focused = false;
  Editor *ed = this->GetEditor();
  if (ed && ed->cursor_a != ed->cursor_b) {
    BufferRange r = {std::min(ed->cursor_a, ed->cursor_b), std::max(ed->cursor_a, ed->cursor_b)};
    std::string sel = ed->buffer.GetRange(r);
    if (!sel.empty() && sel.find('\n') == std::string::npos) {
      search.buf.buf = sel;
      search.buf.cursor = sel.size();
    }
  }
  this->UpdateSearchMatches();
}


static void AddCommandFromLayoutResult(GfxBuilder *gfx, LayoutResultObj *obj, const LayoutResult &layout)
{
  Rect rect = obj->rect;

  if (obj->clipped) {
    gfx->BeginClip(obj->clip_rect);
  }

  switch (obj->element->media_type) {
  case UiMediaType::NONE:
    if (obj->element->color != 0) {
      gfx->AddRect(obj->element->color, obj->rect);
    }
    if (rect.w > 0 && rect.h > 0) {
      bool has_top = obj->element->color_top != 0;
      bool has_bottom = obj->element->color_bottom != 0;
      bool has_left = obj->element->color_left != 0;
      bool has_right = obj->element->color_right != 0;

      if (has_top)
        gfx->AddRect(obj->element->color_top, {rect.x, rect.y, rect.w, 1});
      if (has_bottom)
        gfx->AddRect(obj->element->color_bottom, {rect.x, rect.y + rect.h - 1, rect.w, 1});

      F32 left_y = rect.y + (has_top ? 1 : 0);
      F32 left_h = rect.h - (has_top ? 1 : 0) - (has_bottom ? 1 : 0);

      if (left_h > 0) {
        if (has_left)
          gfx->AddRect(obj->element->color_left, {rect.x, left_y, 1, left_h});
        if (has_right)
          gfx->AddRect(obj->element->color_right, {rect.x + rect.w - 1, left_y, 1, left_h});
      }
    }
    break;
  case UiMediaType::IMAGE:
    gfx->AddImage(obj->element->resource, obj->rect, obj->element->color);
    break;
  case UiMediaType::TEXT:
    gfx->AddText(obj->element->resource, obj->element->text, obj->element->color, obj->rect);
    break;
  case UiMediaType::WRAP_TEXT: {
    // The rect is the lines' stack: each line takes an equal share of it.
    F32 line_height = obj->wrap_count > 0 ? rect.h / (F32)obj->wrap_count : 0;
    for (UZ i = 0; i < obj->wrap_count; i++) {
      Rect line = {rect.x, rect.y + line_height * (F32)i, rect.w, line_height};
      gfx->AddText(obj->element->resource, layout.wrap_lines[obj->wrap_first + i], obj->element->color, line);
    }
    break;
  }
  case UiMediaType::MARKDOWN: {
    // The lines are laid out in layout units, the rect is scaled by the window's scale.
    F32 scale = obj->size.y.size > 0 ? rect.h / obj->size.y.size : 0;
    constexpr F32 QUOTE_STEP = 12, QUOTE_BAR = 3;
    constexpr Rgba RULE_COLOR = 0x444444FF, QUOTE_COLOR = 0x555555FF, CODE_BG = 0x1E1E1EFF;
    for (UZ i = 0; i < obj->wrap_count; i++) {
      UZ at = obj->wrap_first + i;
      const MdLine &line = layout.md_lines[at];
      F32 top = rect.y + layout.md_tops[at] * scale;
      F32 height = layout.md_heights[at] * scale;
      if (line.kind == MdLineKind::RULE) {
        gfx->AddRect(RULE_COLOR, {rect.x, top, rect.w, height});
        continue;
      }
      if (line.kind == MdLineKind::CODE) {
        gfx->AddRect(CODE_BG, {rect.x, top, rect.w, height});
      }
      for (int level = 0; level < line.quote; level++) {
        gfx->AddRect(QUOTE_COLOR, {rect.x + (F32)level * QUOTE_STEP * scale, top, QUOTE_BAR * scale, height});
      }
      F32 start = rect.x + (line.indent + (F32)line.quote * QUOTE_STEP) * scale;
      if (line.kind == MdLineKind::IMAGE) {
        // Looking it up also notices its file changed (FileImages), which
        // lays the markdown out again at the new size.
        const FileImages::Entry *image = layout.res ? layout.res->file_images.Get(*layout.res, line.image) : nullptr;
        if (image) gfx->AddImage(image->res_id, {start, top, line.image_w * scale, height});
        continue;
      }
      for (const MdSegment &seg : line.segments) {
        Rgba color = obj->element->color;
        if (line.kind == MdLineKind::CODE || (seg.style & MD_CODE)) color = 0xE6C07BFF;
        else if ((seg.style & MD_LINK) || seg.link >= 0) color = 0x7AA2F7FF;
        gfx->AddText(MdFontId(seg.style), seg.text, color, {start + seg.x * scale, top, rect.w, height});
      }
    }
    break;
  }
  }

  if (obj->clipped) {
    gfx->EndClip();
  }
}

static SDL_HitTestResult WithinHittableArea(const SDL_Point *area, int width, int height, int border_size)
{
  int dir_x = 0;
  int dir_y = 0;

  if (area->x < border_size) {
    dir_x = -1;
  } else if (area->x > width - border_size) {
    dir_x = 1;
  }

  if (area->y < border_size) {
    dir_y = -1;
  } else if (area->y > height - border_size) {
    dir_y = 1;
  }

  if (dir_x == -1 && dir_y ==  0) return SDL_HITTEST_RESIZE_LEFT;
  if (dir_x ==  1 && dir_y ==  0) return SDL_HITTEST_RESIZE_RIGHT;
  if (dir_x ==  0 && dir_y == -1) return SDL_HITTEST_RESIZE_TOP;
  if (dir_x ==  0 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOM;
  if (dir_x == -1 && dir_y == -1) return SDL_HITTEST_RESIZE_TOPLEFT;
  if (dir_x ==  1 && dir_y == -1) return SDL_HITTEST_RESIZE_TOPRIGHT;
  if (dir_x ==  1 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
  if (dir_x == -1 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOMLEFT;

  return SDL_HITTEST_NORMAL;
}

static SDL_HitTestResult HitTest(SDL_Window *win, const SDL_Point *area, void *data)
{
  RedactorWindow *window = (RedactorWindow*)data;
  if (!window) return SDL_HITTEST_NORMAL;

  SDL_HitTestResult result = SDL_HITTEST_NORMAL;

  F32 px = (F32)area->x * window->pixel_ratio;
  F32 py = (F32)area->y * window->pixel_ratio;

  if (window->titlebar_hash != 0 && window->focus.GetImmediateHoverHash({px, py}) == window->titlebar_hash) {
    result = SDL_HITTEST_DRAGGABLE;
  }

  int window_w, window_h;
  SDL_GetWindowSize(win, &window_w, &window_h);

  if (!(SDL_GetWindowFlags(win) & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN))) {
    SDL_HitTestResult _result = WithinHittableArea(area, window_w, window_h, 10);
    if (_result != SDL_HITTEST_NORMAL) {
      // Only the top edge/corners sit under real titlebar buttons (file
      // menu icons, minimize/maximize/close) — don't let those resize
      // zones steal clicks from them. Left/right/bottom never have small
      // buttons flush against the physical edge, but editor/sidebar/
      // terminal content is interactive and does reach those edges, so
      // excluding "any interactive element" there blocked edge resize
      // entirely.
      // A scrollbar along an edge (an editor's, at the window's right) keeps
      // all of it but the edge's outermost pixels.
      if (window->ScrollbarAt(px, py)) {
        _result = WithinHittableArea(area, window_w, window_h, 3);
      }
      bool near_top = (_result == SDL_HITTEST_RESIZE_TOP || _result == SDL_HITTEST_RESIZE_TOPLEFT || _result == SDL_HITTEST_RESIZE_TOPRIGHT);
      bool over_button = false;
      if (near_top) {
        U64 hover_hash = window->focus.GetImmediateHoverHash({px, py});
        over_button = hover_hash != 0 && hover_hash != window->titlebar_hash;
      }
      if (!over_button) {
        result = _result;
      }
    }
  }

  return result;
}


void PutTooltip(UiBuilder &ui, ConstCStr text)
{
  s_tooltip_regs.push_back({ui.current->hash, text});
}

// compact: the text Button's vertical padding, so icons sit at the same height as labels in a bar.
bool PutIconButton(UiBuilder &ui, ConstCStr res_id, F32 size, ConstCStr id,
                   bool selected, ConstCStr tooltip, bool compact)
{
  bool pressed = false;

  ui.BeginRow();
    ui.SetID(id);
    if (tooltip) PutTooltip(ui, tooltip);
    if (ui.IsHovered() || selected) {
      ui.SetColor(0x444444FF);
    }
    ui.SetPointerCursor();
    pressed = ui.IsClicked();
    ui.SetPadding(10, compact ? 2 : 10);
    ui.MediaImage(res_id, size, 0xCCCCCCFF);
  ui.End();

  return pressed;
}

static void PutTooltips(RedactorWindow &window, UiBuilder &ui)
{
  // Find tooltip text for the currently hovered element
  ConstCStr tip_text = nullptr;
  U64 hovered = window.focus.hovered_element_hash;
  for (auto &reg : s_tooltip_regs) {
    if (reg.hash == hovered) {
      tip_text = reg.text;
      break;
    }
  }
  // Snapshot every tooltip (keyed by element hash) as accessible-name hints for
  // icon-only buttons, before the per-frame registry is cleared.
  window.a11y_tooltips.clear();
  for (auto &reg : s_tooltip_regs)
    if (reg.text) window.a11y_tooltips[reg.hash] = reg.text;
  s_tooltip_regs.clear();

  if (!tip_text) {
    window.tooltip.hover_hash = 0;
    return;
  }

  // Reset timer when hovering a new element
  if (hovered != window.tooltip.hover_hash) {
    window.tooltip.hover_hash = hovered;
    window.tooltip.hover_start_ticks = SDL_GetTicks();
  }

  // Wait for delay
  Uint64 elapsed = SDL_GetTicks() - window.tooltip.hover_start_ticks;
  if (elapsed < RedactorWindow::TooltipState::DELAY_MS) return;

  // Suppress during modals
  if (window.action_menu.open || window.file_switcher.open || window.symbol_picker.open || window.color_picker.open ||
      window.context_menu.open || window.menu_bar.IsOpen() || window.tab_drag.dragging) return;

  // Render floating tooltip near cursor
  auto [out_w, out_h] = window.GetOutputSize();
  F32 tip_x = (F32)window.focus.mouse_x / window.scale + 12;
  F32 tip_y = (F32)window.focus.mouse_y / window.scale + 12;
  F32 log_win_w = (F32)out_w / window.scale;
  F32 log_win_h = (F32)out_h / window.scale;
  if (tip_x > log_win_w - 100) tip_x = log_win_w - 100;
  if (tip_y > log_win_h - 30) tip_y = log_win_h - 30;

  ui.BeginScreen();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetInteractive(false);
    ui.SetPadding(tip_x, tip_y);
    ui.BeginRow();
      ui.SetInteractive(false);
      ui.SetColor(0x333333EE);
      ui.SetBorder(0x666666FF);
      ui.SetPadding(6, 4);
      ui.MediaText("font.ui", tip_text, 0xCCCCCCFF);
    ui.End();
  ui.End();
}

void RedactorWindow::ShowToast(std::string text, Toast::Level level, std::function<void()> on_click)
{
  this->toasts.Show(SDL_GetTicks(), std::move(text), level, std::move(on_click));
  // A toast has to appear even if nothing else asked for a frame.
  if (this->app) this->app->RequestFrame();
}

bool RedactorWindow::WantsContinuousFrame()
{
  // A visible toast must keep being drawn so it can expire on its own.
  if (!this->toasts.toasts.empty()) return true;
  // A smooth scroll still easing toward its target (Editor.cpp approaches
  // view.scroll to target_scroll by halves each frame).
  for (auto *leaf : this->dock.GetAllLeaves()) {
    if (!leaf || leaf->editor_index < 0) continue;
    Editor *ed = this->app->editor_controller.GetEditorAt(leaf->editor_index);
    if (!ed) continue;
    if (SDL_fabsf(ed->view.scroll - ed->target_scroll) > 0.5f) return true;
    if (SDL_fabsf(ed->view.scroll_x - ed->target_scroll_x) > 0.5f) return true;
  }
  return false;
}

static bool _ToastContains(const FocusElement *element, F32 x, F32 y)
{
  return element && x >= element->rect.x && x < element->rect.x + element->rect.w && y >= element->rect.y &&
         y < element->rect.y + element->rect.h;
}

bool RedactorWindow::HandleToastClick(F32 x, F32 y)
{
  for (const ToastHit &hit : this->toast_hits) {
    if (!_ToastContains(this->focus.Get(hit.card_hash), x, y)) continue;
    bool on_x = _ToastContains(this->focus.Get(hit.x_hash), x, y);
    std::function<void()> action;
    for (Toast &toast : this->toasts.toasts) {
      if (toast.id == hit.id && !on_x) action = std::move(toast.on_click);
    }
    this->toasts.Dismiss(hit.id);
    this->toast_hits.clear();
    if (action) action();
    return true;
  }
  return false;
}

// Cards stacked up from the bottom-right corner, newest at the bottom. A click
// runs the toast's action and dismisses it; the x only dismisses (HandleToastClick).
static void PutToasts(RedactorWindow &window, UiBuilder &ui)
{
  // A toast under the mouse stays.
  window.toast_hovered_id = 0;
  for (const auto &hit : window.toast_hits) {
    if (_ToastContains(window.focus.Get(hit.card_hash), (F32)window.focus.mouse_x, (F32)window.focus.mouse_y)) {
      window.toast_hovered_id = hit.id;
    }
  }
  window.toasts.Expire(SDL_GetTicks(), window.toast_hovered_id);
  window.toast_hits.clear();
  if (window.toasts.toasts.empty()) return;

  ui.BeginScreen();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetInteractive(false);
    ui.SetAlign(1.0f, 1.0f);
    ui.SetPadding(16, 44);
    ui.BeginColumn();
      ui.SetDims(ui.DimAuto(), ui.DimAuto());
      for (const Toast &toast : window.toasts.toasts) {
        Rgba edge = toast.level == Toast::Level::FAILED ? 0xF7768EFF : toast.level == Toast::Level::WARN ? 0xE0AF68FF : 0x7AA2F7FF;
        RedactorWindow::ToastHit hit{toast.id, 0, 0};
        ui.BeginRow();
          ui.SetID(TempStringBuf::Fmt("toast_%llu", (unsigned long long)toast.id).data);
          hit.card_hash = ui.current->hash;
          ui.SetDims(ui.DimAuto(), ui.DimAuto());
          ui.SetColor(0x2A2A2AF2);
          ui.SetBorder(0x555555FF);
          ui.SetPointerCursor();
          ui.BeginColumn();
            ui.SetDims(ui.DimPx(4), ui.DimProp(1));
            ui.SetInteractive(false);
            ui.SetColor(edge);
          ui.End();
          ui.BeginRow();
            ui.SetDims(ui.DimAuto(), ui.DimAuto());
            ui.SetPadding(10, 6);
            ui.SetInteractive(false);
            ui.MediaText("font.ui", toast.text, 0xDDDDDDFF);
          ui.End();
          ui.BeginRow();
            ui.SetID(TempStringBuf::Fmt("toast_x_%llu", (unsigned long long)toast.id).data);
            hit.x_hash = ui.current->hash;
            ui.SetPadding(8, 6);
            ui.MediaText("font.ui", "x", 0x8A8A8AFF);
          ui.End();
        ui.End();
        window.toast_hits.push_back(hit);
        ui.InsertGap(0, 6);
      }
    ui.End();
  ui.End();
}

void MaximizeOrRestore(SDL_Window *window)
{
  if (SDL_GetWindowFlags(window)&SDL_WINDOW_MAXIMIZED) {
    SDL_RestoreWindow(window);
  } else {
    SDL_MaximizeWindow(window);
  }
}

const RedactorWindow::ContextZoneEntry *RedactorWindow::FindContextZone(Vector2f pos)
{
  for (auto it = this->context_zones_prev.rbegin(); it != this->context_zones_prev.rend(); ++it) {
    Rect rect = it->rect;
    if (it->hash) {
      if (it->exact && this->focus.GetImmediateHoverHash(pos) != it->hash) continue;
      FocusElement *fe = this->focus.Get(it->hash);
      if (!fe) continue;
      rect = fe->rect;
    }
    SDL_FPoint p = {pos.x, pos.y};
    if (SDL_PointInRectFloat(&p, &rect)) return &*it;
  }
  return nullptr;
}

// The terminal_* settings a terminal reads as it draws and takes input.
static void _ApplyTerminalSettings(TerminalUI &term, const Config &config)
{
  term.copy_on_select = TerminalUI::ParseCopyOnSelect(config.terminal_copy_on_select);
  term.line_height = config.terminal_line_height;
  term.padding = config.terminal_padding;
  term.letter_spacing = config.terminal_letter_spacing;
  term.bold_is_bright = config.terminal_bold_is_bright;
  term.default_cursor_style = config.terminal_cursor_style == "bar"       ? VtWindow::CursorStyle::Bar
                            : config.terminal_cursor_style == "underline" ? VtWindow::CursorStyle::Underline
                                                                          : VtWindow::CursorStyle::Block;
  term.default_cursor_blink = config.terminal_cursor_blink;
  term.option_as_alt = TerminalUI::ParseOptionAsAlt(config.terminal_option_as_alt);
  if (term.word_delimiters_utf8 != config.terminal_word_delimiters) {
    term.SetWordDelimiters(config.terminal_word_delimiters);
  }
  // A smaller limit lets go of the oldest rows now, not as more come.
  term.m_vt.scrollback_limit = (UZ)std::max(0, config.terminal_scrollback);
  while (term.m_vt.scrollback.size() > term.m_vt.scrollback_limit) term.m_vt.scrollback.pop_front();
  term.scroll_offset = std::min<I64>(term.scroll_offset, (I64)term.m_vt.scrollback.size());
}

// Where the answer to an editor's ghost text request goes: into the
// suggestion, if it's still the one asked for and the cursor hasn't moved
// (and the editor is still open: its lifeline).
static auto GhostTextReply(Editor &editor) -> LlmReply
{
  return {
    .owner = editor.lifeline.Watching(),
    .on_chunk = [&editor](const LlmChunk &chunk) {
      if (chunk.id == editor.ghost.request_id && chunk.success) editor.ghost.Add(editor.cursor_a, chunk.delta);
    },
    .on_response = [&editor](const LlmResponse &resp) {
      if (resp.id == editor.ghost.request_id && resp.success) editor.ghost.Set(editor.cursor_a, resp.completion);
    },
  };
}

static void RenderFrame(RedactorWindow &window, UiBuilder &ui)
{
  // Swap rather than move: the moved-from vector would lose its capacity, and
  // every frame would then regrow it from nothing.
  std::swap(window.context_zones, window.context_zones_prev);
  window.context_zones.clear();
  window.res.pack.SetRenderFontSize("font.ui", window.scale*20);
  window.res.pack.SetRenderFontSize("font.ui.small", window.scale*15);
  window.res.pack.SetRenderFontSize("font.ui.bold", window.scale*20);
  window.res.pack.SetRenderFontSize("font.ui.italic", window.scale*20);
  window.res.pack.SetRenderFontSize("font.ui.h1", window.scale*28);
  window.res.pack.SetRenderFontSize("font.ui.h2", window.scale*24);
  window.res.pack.SetRenderFontSize("font.ui.h3", window.scale*22);
  window.res.pack.SetRenderFontSize("font.ui.code", window.scale*18);
  window.res.pack.SetRenderFontSize("font.code", window.scale*20*window.font_scale);
  for (const char *id : {"font.code.bold", "font.code.italic", "font.code.bold_italic"}) {
    window.res.pack.SetRenderFontSize(id, window.scale*20*window.font_scale);
  }
  window.res.pack.SetRenderFontSize("font.terminal", window.scale*window.app->config.terminal_font_size*window.terminal_font_scale);
  for (const char *id : {"font.terminal.bold", "font.terminal.italic", "font.terminal.bold_italic"}) {
    window.res.pack.SetRenderFontSize(id, window.scale*window.app->config.terminal_font_size*window.terminal_font_scale);
  }
  window.res.pack.SetRenderFontSize("font.filetree", window.scale*15*window.GetSidebarZoom(SidebarViewKind::FILE_TREE));
  window.res.pack.SetRenderFontSize("font.sidebar", window.scale*20*window.GetSidebarZoom(window.sidebar_view));
  window.res.pack.SetRenderFontSize("font.sidebar.small", window.scale*15*window.GetSidebarZoom(window.sidebar_view));
  window.res.pack.SetFontPhase(FontPhase::RENDER);

  UiBuilderResult ui_result = ui.Leak();
  LayoutResult &layout_result = window.layout_result;
  Layout(&ui_result, &window.focus, window.scale, &layout_result);

  // Build this frame's accessibility tree from the layout and sync it to any
  // screen reader. Cheap and safe when no assistive tech is listening.
  if (window.a11y.Running()) {
    Editor *a11y_ed = window.GetEditor();
    std::string a11y_title =
        (a11y_ed && a11y_ed->file_target.is_file && !a11y_ed->file_target.filename.empty())
            ? a11y_ed->file_target.filename + " — Redactor"
            : std::string("Redactor");
    window.a11y.Update(layout_result, window.focus, a11y_ed, a11y_title.c_str(),
                       &window.a11y_tooltips);
  }

  GfxBuilder gfx = GfxBuilder::Begin(&window.gfx_buffer);

  // Set again below only if the active editor actually has a minimap this frame.
  // Otherwise the previous editor's rectangle stayed behind and swallowed clicks.
  window.minimap.rect = {};

  HighlightScopes &hl = window.app->hl;
  ScrollbarSetFrame(window.scale, hl.GetOr(hl.Map("editor.scrollbar.track"), {0xFFFFFF22}).color,
                    hl.GetOr(hl.Map("editor.scrollbar.thumb"), {0xFFFFFF66}).color,
                    {(F32)window.focus.mouse_x, (F32)window.focus.mouse_y});

  // Scrolling elements whose scrollbars go over their children, once those are drawn.
  std::vector<LayoutResultObj*> scrollbars_due;
  auto draw_scrollbars_due = [&](UZ before) {
    while (!scrollbars_due.empty() && scrollbars_due.back()->end <= before) {
      LayoutResultObj *owner = scrollbars_due.back();
      scrollbars_due.pop_back();
      if (FocusElement *elem = window.focus.Get(owner->element->hash)) {
        if (owner->clipped) gfx.BeginClip(owner->clip_rect);
        elem->scrollbar.Draw(gfx);
        if (owner->clipped) gfx.EndClip();
      }
    }
  };

  window.SyncPaneTerminals();

  for (UZ i = 0; i < layout_result.count; i++) {
    LayoutResultObj *obj = &layout_result.results[i];
    draw_scrollbars_due(i);

    if (obj->element->hash != 0) {
      window.focus.AddElement(obj->element->hash, obj->rect, obj->clip_rect, i);
      FocusElement *elem = window.focus.Get(obj->element->hash);
      if (elem->scroll_direction != ScrollDirection::NONE) {
        if (obj->element->no_scrollbar) {
          elem->scrollbar.Hide();
        } else {
          bool vertical = elem->scroll_direction == ScrollDirection::VERTICAL;
          F32 viewport = vertical ? obj->size.y.size - obj->element->padding_y * 2 : obj->size.x.size - obj->element->padding_x * 2;
          elem->scrollbar.Place(elem->rect, vertical ? ScrollAxis::VERTICAL : ScrollAxis::HORIZONTAL, viewport,
                                vertical ? elem->scroll_max.y : elem->scroll_max.x, vertical ? -elem->scroll.y : -elem->scroll.x);
          elem->scrollbar_order = obj->end;
          if (elem->scrollbar.Visible()) scrollbars_due.push_back(obj);
        }
      }
    }

    AddCommandFromLayoutResult(&gfx, obj, layout_result);

    if (obj->element->id.starts_with("leaf_")) {
      uint64_t leaf_id = 0;
      { std::string id_str(obj->element->id.substr(5)); if (!id_str.empty()) leaf_id = std::stoull(id_str); }
      DockNode *leaf = window.dock.FindNode(leaf_id);
      if (leaf) leaf->computed_rect = obj->rect;
    }
    
    if (obj->element->id.starts_with("editor_")) {
      uint64_t leaf_id = 0;
      { std::string id_str(obj->element->id.substr(7)); if (!id_str.empty()) leaf_id = std::stoull(id_str); }
      DockNode *leaf = window.dock.FindNode(leaf_id);
      // If unsplit (root is a leaf), follow active leaf's editor; otherwise -1 means empty/home
      DockNode *active_leaf = window.dock.GetActiveLeaf();
      int ei = (leaf && leaf->editor_index >= 0)
        ? leaf->editor_index
        : (leaf == active_leaf && active_leaf->editor_index >= 0 ? active_leaf->editor_index : -1);
      Editor *editor = leaf ? window.app->editor_controller.GetEditorAt(ei) : nullptr;
      if (editor && !editor->IsSpecialTab()) {
        editor->is_hovered = window.focus.IsHovered(obj->element->hash);
        editor->SetRect(obj->rect);
        TerminalView *terminal = TerminalViewOf(editor);
        if (terminal) _ApplyTerminalSettings(*terminal->term, window.app->config);
        // (A terminal has no text to cut or lines to act on: no menu, as in the panel.)
        if (!terminal) window.RegisterContextZone({.zone = RedactorWindow::ContextZone::EDITOR, .rect = editor->rect, .leaf_id = leaf_id});
        editor->vim_mode = window.app->config.vim_mode;
        // The minimap is its scrollbar (tables have none: see PutDockNode).
        editor->show_vscrollbar = (!window.minimap.show || editor->CanShowTable()) && editor->HasTextContent();

        if (editor == window.GetEditor() && window.search_view.pending_nav) {
          window.search_view.pending_nav = false;
          int line0 = window.search_view.pending_line;
          int col   = window.search_view.pending_column;
          int qlen  = (int)window.search_view.pending_query.size();
          editor->cursor_a = {line0, col};
          editor->cursor_b = {line0, col + qlen};
          editor->CenterScrollToCursor();
          editor->Focus();
        }

        if (editor == window.GetEditor() && window.app->config.llm.enabled && !editor->is_diff) {
          Uint64 now_ticks = SDL_GetTicks();
          if (editor->ghost.pending && (now_ticks - editor->last_edit_time >= (Uint64)window.app->config.llm.debounce_ms)) {
            I32 start_line = std::max(0, editor->cursor_a.line - 100);
            I32 end_line = std::min((I32)editor->buffer.lines.size() - 1, editor->cursor_a.line + 50);

            std::string prefix = editor->buffer.GetRange({BufferCurs{start_line, 0}, editor->cursor_a});
            std::string suffix = editor->buffer.GetRange({editor->cursor_a, BufferCurs{end_line, editor->buffer.LineLength(end_line)}});

            // A newer suggestion is wanted: the one still coming is cut off.
            LlmService &llm = window.app->llm_service;
            llm.Cancel(editor->ghost.request_id);
            editor->ghost.Start(editor->cursor_a,
                llm.RequestCompletion(GhostTextReply(*editor), prefix, suffix, editor->file_target.filename));
          }
        }

        // Sync DAP debugger state (breakpoints and execution pointer)
        if (editor == window.GetEditor() && editor->file_target.is_file && !editor->file_target.filename.empty()) {
          editor->breakpoints = window.app->dap.GetBreakpointLines(editor->file_target.filename);
          if (window.app->dap.state == DapSessionState::PAUSED && window.app->dap.stopped_file == editor->file_target.filename) {
            editor->execution_line = window.app->dap.stopped_line;
          } else {
            editor->execution_line = -1;
          }

          if (!editor->on_breakpoints_changed) {
            editor->on_breakpoints_changed = [&window](const std::string &file, const std::vector<int> &lines) {
              window.app->dap.breakpoints[file].clear();
              for (int l : lines) {
                window.app->dap.breakpoints[file].push_back({.line = l, .verified = true});
              }
              if (window.app->dap.client && window.app->dap.client->IsRunning()) {
                window.app->dap.client->SetBreakpoints(file, lines);
              }
            };
          }
        }

        editor->Draw(gfx, window.res.pack);
      }
    }
    // The panel's edge that faces the editor, not the editor's: there's no editor on Home or with no file open.
    if (window.layout.show_sidebar_panel && obj->element->id == "sidebar_panel") {
      window.layout.sidebar_edge_x = window.app->config.sidebar_side == "right" ? obj->rect.x : obj->rect.x + obj->rect.w;
      window.layout.sidebar_panel_rect = obj->rect;
    }
    if (obj->element->id == "agent_only_panel") {
      window.layout.agent_only_panel_rect = obj->rect;
    }
    if (window.minimap.show && obj->element->id.starts_with("minimap_")) {
      uint64_t leaf_id = 0;
      { std::string id_str(obj->element->id.substr(8)); if (!id_str.empty()) leaf_id = std::stoull(id_str); }
      DockNode *leaf = window.dock.FindNode(leaf_id);
      int ei = leaf ? leaf->editor_index : -1;
      auto editor = window.app->editor_controller.GetEditorAt(ei);
      
      if (editor && !editor->CanShowTable() && editor->HasTextContent()) {
        if (leaf == window.dock.GetActiveLeaf()) {
          window.minimap.rect = obj->rect;
        }
      F32 line_height = TTF_GetFontSize(window.res.pack.GetFont("font.code")) * 1.5f;
      F32 content_height = line_height * editor->buffer.lines.size();
      const auto *diffs = !editor->is_diff ? &editor->gutter_diffs : nullptr;
      const auto *conflicts = !editor->is_diff ? &editor->conflict_blocks : nullptr;
      std::vector<BufferRange> selections;
      for (const auto &c : editor->GetAllCursors()) {
        selections.push_back(editor->buffer.SanitizeRange({std::min(c.active, c.anchor), std::max(c.active, c.anchor)}));
      }
      DrawMinimap(gfx, obj->rect, editor->buffer, editor->GetHighlights(),
                  editor->view.scroll, content_height, editor->TextRect().h, editor->hl, window.res.pack.tab_width, diffs, conflicts, &selections);
      }
    }
    if (window.layout.show_term && obj->element->id == "terminal_wrapper") {
      window.layout.terminal_edge_y = obj->rect.y;
    }
    if (window.layout.show_term && obj->element->id == "term") {
      auto *term = window.GetLeftTerminal();
      if (term) {
        if (term->focus_requested) {
          window.focus.focused_element_hash = obj->element->hash;
          term->focus_requested = false;
        }
        term->is_focused = window.focus.IsFocused(obj->element->hash);
        _ApplyTerminalSettings(*term, window.app->config);
        term->SetViewport(obj->rect, window.res.pack);
        term->Draw(window.res.pack, gfx);
      }
      window.layout.terminal_bottom_y = obj->rect.y + obj->rect.h;
      window.layout.terminal_left_x = obj->rect.x;
      window.layout.terminal_right_x = obj->rect.x + obj->rect.w;
    }
    if (window.layout.show_term && obj->element->id == "term_split") {
      auto *term = window.GetRightTerminal();
      if (term) {
        if (term->focus_requested) {
          window.focus.focused_element_hash = obj->element->hash;
          term->focus_requested = false;
        }
        term->is_focused = window.focus.IsFocused(obj->element->hash);
        _ApplyTerminalSettings(*term, window.app->config);
        term->SetViewport(obj->rect, window.res.pack);
        term->Draw(window.res.pack, gfx);
      }
      window.layout.terminal_bottom_y = obj->rect.y + obj->rect.h;
      window.layout.terminal_right_x = obj->rect.x + obj->rect.w;
    }
    if (obj->element->id == "statusbar") {
      window.layout.status_bar_top_y = obj->rect.y;
    }
  }

  draw_scrollbars_due(layout_result.count);

  // Propagate leaf rects up to split nodes for divider hit-testing
  window.dock.PropagateRects();

  gfx.End();
  window.gfx.Render(&window.gfx_buffer, &window.res.pack);
  ui.Free();

  if (!window.screenshot_and_exit_path.empty()) {
    Owned<SDL_Surface *, SDL_DestroySurface> surface(SDL_RenderReadPixels(window.sdl_renderer, NULL));
    if (surface) {
      SDL_SaveBMP(surface, window.screenshot_and_exit_path.c_str());
    }
    window.app->quit = true;
    return;
  }

  SDL_RenderPresent(window.sdl_renderer);

}

static void ProcessCommands(RedactorWindow &window)
{
  CmdBufRead read(window.cmd_buf);
  while (read.HasCmd()) {
    auto cmd = read.GetCmd();
    if (cmd == "editor:save") {
      auto tab_id = read.GetInt();
      auto filename = read.GetStr();
      window.app->editor_controller.SaveAs(tab_id, filename);
    } else {
      Doctor::LogError("Unknown command: %.*s", cmd.size(), cmd.data());
    }
  }

}

struct _WindowFont
{
  const char *id;
  std::string path;
  F32 size;
  U32 style;
  std::vector<std::string> fallbacks;
};

// The fonts the config asks for, by resource id.
static auto _WindowFonts(const Config &config) -> std::vector<_WindowFont>
{
  // Characters the fonts lack come from these: the configured ones, then the
  // system's (symbols, CJK, emoji).
  std::vector<std::string> sans_fallbacks = config.font_fallback;
  std::vector<std::string> mono_fallbacks = config.font_fallback;
  for (const std::string &path : SystemFallbackFonts(false)) sans_fallbacks.push_back(path);
  for (const std::string &path : SystemFallbackFonts(true)) mono_fallbacks.push_back(path);

  std::vector<_WindowFont> fonts = {
    {"font.ui", config.font_ui, 20, TTF_STYLE_NORMAL, sans_fallbacks},
    {"font.ui.small", config.font_ui, 15, TTF_STYLE_NORMAL, sans_fallbacks},
  };
  // For markdown: the font's own bold and italic faces, or else made from the
  // regular one (TTF_STYLE_*).
  auto exists = [](const std::string &path) { std::error_code ec; return std::filesystem::is_regular_file(path, ec); };
  for (auto [id, style, name, configured] : {std::tuple{"font.ui.bold", TTF_STYLE_BOLD, "Bold", &config.font_ui_bold},
                                             std::tuple{"font.ui.italic", TTF_STYLE_ITALIC, "Italic", &config.font_ui_italic}}) {
    std::string face = !configured->empty() ? *configured : FindStyleFace(Paths::Resource(config.font_ui), name, exists);
    std::string path = face.empty() ? config.font_ui : face;
    U32 synthesized = face.empty() ? (U32)style : TTF_STYLE_NORMAL;
    fonts.push_back({id, path, 20, synthesized, sans_fallbacks});
    if (style == TTF_STYLE_BOLD) {
      // Headings: bold, larger (MD_H1-MD_H3; H4-H6 use font.ui.bold).
      for (auto [heading, size] : {std::pair{"font.ui.h1", 28.0f}, std::pair{"font.ui.h2", 24.0f}, std::pair{"font.ui.h3", 22.0f}}) {
        fonts.push_back({heading, path, size, synthesized, sans_fallbacks});
      }
    }
  }
  // The code font at UI size: font.code follows the editor's zoom as well.
  fonts.push_back({"font.ui.code", config.font_code, 18, TTF_STYLE_NORMAL, mono_fallbacks});
  fonts.push_back({"font.code", config.font_code, 20, TTF_STYLE_NORMAL, mono_fallbacks});
  // Bold and italic code: the font's own faces next to it, or else faux from it.
  // Drive weighted/shaped syntax (keywords, comments) — mainly the e-ink second
  // axis, but available to any theme that marks a scope bold/italic.
  for (auto [id, name, style] : {std::tuple{"font.code.bold", "Bold", (U32)TTF_STYLE_BOLD},
                                 std::tuple{"font.code.italic", "Italic", (U32)TTF_STYLE_ITALIC},
                                 std::tuple{"font.code.bold_italic", "BoldItalic", (U32)(TTF_STYLE_BOLD | TTF_STYLE_ITALIC)}}) {
    std::string face = FindStyleFace(Paths::Resource(config.font_code), name, exists);
    fonts.push_back({id, face.empty() ? config.font_code : face, 20,
                     face.empty() ? style : (U32)TTF_STYLE_NORMAL, mono_fallbacks});
  }
  fonts.push_back({"font.terminal", config.TerminalFont(), config.terminal_font_size, TTF_STYLE_NORMAL, mono_fallbacks});
  // Bold and italic text in the terminal: the font's own faces next to it,
  // or else made from it.
  for (auto [id, name, style] : {std::tuple{"font.terminal.bold", "Bold", (U32)TTF_STYLE_BOLD},
                                 std::tuple{"font.terminal.italic", "Italic", (U32)TTF_STYLE_ITALIC},
                                 std::tuple{"font.terminal.bold_italic", "BoldItalic", (U32)(TTF_STYLE_BOLD | TTF_STYLE_ITALIC)}}) {
    std::string face = FindStyleFace(Paths::Resource(config.TerminalFont()), name, exists);
    fonts.push_back({id, face.empty() ? config.TerminalFont() : face, config.terminal_font_size,
                     face.empty() ? style : (U32)TTF_STYLE_NORMAL, mono_fallbacks});
  }
  fonts.push_back({"font.filetree", config.font_ui, 15, TTF_STYLE_NORMAL, sans_fallbacks});
  fonts.push_back({"font.sidebar", config.font_ui, 20, TTF_STYLE_NORMAL, sans_fallbacks});
  fonts.push_back({"font.sidebar.small", config.font_ui, 15, TTF_STYLE_NORMAL, sans_fallbacks});
  return fonts;
}

void RedactorWindow::ApplyFonts()
{
  for (const _WindowFont &font : _WindowFonts(this->app->config)) {
    this->res.pack.ReplaceFont(font.id, font.path, font.style, font.fallbacks);
  }
}

RedactorWindow::RedactorWindow(RedactorApp *owner, const char *title, int w, int h)
  : app(owner)
{
  // Folder searches and replace previews read files on the app's job pool.
  if (owner) this->search_view.pool = &owner->job_pool;
  this->shortcut_view.Register(Shortcut::Parse("ctrl+S"), "Save");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+O"), "Open");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+N"), "New");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+W"), "Close");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+A"), "Select All");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+C"), "Copy");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+X"), "Cut");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+V"), "Paste");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+Z"), "Undo");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+shift+Z"), "Redo");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+Y"), "Redo");
  this->shortcut_view.Register(Shortcut::Parse("alt+UP"), "Move Line Up");
  this->shortcut_view.Register(Shortcut::Parse("alt+DOWN"), "Move Line Down");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+F"), "Find in Buffer");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+H"), "Find and Replace");
  this->shortcut_view.Register(Shortcut::Parse("F12"), "Go to Definition");
  this->shortcut_view.Register(Shortcut::Parse("shift+F12"), "Find All References");
  this->shortcut_view.Register(Shortcut::Parse("F2"), "Rename Symbol");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+."), "Quick Fix / Code Actions");
  this->shortcut_view.Register(Shortcut::Parse("shift+alt+F"), "Format Document");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+I"), "Hover Information");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+M"), "Toggle Minimap");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+P"), "Quick Open File");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+shift+P"), "Command Palette");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+shift+O"), "Go to Symbol in Editor");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+T"), "Go to Symbol in Workspace");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+shift+C"), "Terminal Copy");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+shift+V"), "Terminal Paste");

  AssertSDL(SDL_CreateWindowAndRenderer(title, w, h, SDL_WINDOW_MOUSE_FOCUS|SDL_WINDOW_RESIZABLE|SDL_WINDOW_BORDERLESS|SDL_WINDOW_HIGH_PIXEL_DENSITY, &this->sdl_window, &this->sdl_renderer), "Couldn't create window/renderer");
#ifdef REDACTOR_WEB
  // Size the canvas to the page (or the iframe it's embedded in) and follow
  // the browser's resizes. Otherwise the canvas keeps the w x h drawing buffer
  // asked for above, stretched to whatever CSS gives it, until the first resize.
  // SDL ignores this when CSS sizes the canvas, so misc/shell_web.html doesn't.
  // Set after the renderer, not as a creation flag: creating the renderer
  // recreates the window, and SDL 3.4's fill-document teardown throws in the
  // browser when the first window is destroyed, leaving the canvas blank.
  SDL_SetWindowFillDocument(this->sdl_window, true);
#endif
#ifndef REDACTOR_WEB
  SDL_SetRenderVSync(this->sdl_renderer, 1);
#else
  // Deliberately not set on the web. SDL can't confirm a swap interval there, so it
  // falls back to emulating vsync by busy-waiting inside SDL_RenderPresent until 16.7 ms
  // have passed (87% of each frame's CPU in a profile), and setting vsync to 0 instead
  // moves the loop onto setTimeout. Leaving it alone keeps the browser's
  // requestAnimationFrame pacing and none of the busy-wait.
#endif
  this->sdl_textengine = TTF_CreateRendererTextEngine(this->sdl_renderer);
  AssertSDL(this->sdl_textengine, "Couldn't create text engine");
  SDL_SetRenderDrawBlendMode(this->sdl_renderer, SDL_BLENDMODE_BLEND);
  SDL_StartTextInput(this->sdl_window);
  SDL_SetWindowMinimumSize(this->sdl_window, 400, 200);
  // Bring up the screen-reader bridge. Inert if no assistive tech is present.
  this->a11y.Init("Redactor");

  this->gfx = GfxRenderer::Create(this->sdl_renderer, this->sdl_window, this->sdl_textengine);
  this->res = ResLoader::Create();
  for (const _WindowFont &font : _WindowFonts(this->app->config)) {
    this->res.AddFont(font.id, font.path, font.size, font.style, font.fallbacks);
  }
  // The app clamps the loaded settings (Config::ClampToValid); this also
  // covers a Config set up without it.
  this->res.pack.tab_width = Math::Clamp(this->app->config.editor.tab_size, 1, 8);
  this->res.AddImage("img.icons", "assets/icons2.png");

  this->res.AddSubImage("img.icons.close",        "img.icons", {64*2,  0, 64, 64});
  this->res.AddSubImage("img.icons.maximize",     "img.icons", {64*1,  0, 64, 64});
  this->res.AddSubImage("img.icons.minimize",     "img.icons", {64*0,  0, 64, 64});
  this->res.AddSubImage("img.icons.sidebar.on",   "img.icons", {64*3,  0, 64, 64});
  this->res.AddSubImage("img.icons.sidebar.off",  "img.icons", {64*4,  0, 64, 64});
  this->res.AddSubImage("img.icons.expand",       "img.icons", {64*5,  0, 64, 64});
  this->res.AddSubImage("img.icons.doctor",       "img.icons", {64*8,  0, 64, 64});
  this->res.AddSubImage("img.icons.file_tree",    "img.icons", {64*11, 0, 64, 64});
  this->res.AddSubImage("img.icons.autocomplete", "img.icons", {64*5,  0, 64, 64});
  this->res.AddSubImage("img.icons.collapse",     "img.icons", {64*0,  0, 64, 64});
  this->res.AddSubImage("img.icons.extensions",   "img.icons", {64*6,  0, 64, 64});
  this->res.AddSubImage("img.icons.term",         "img.icons", {64*7,  0, 64, 64});
  this->res.AddSubImage("img.icons.open_file",    "img.icons", {64*9,  0, 64, 64});
  this->res.AddSubImage("img.icons.search",       "img.icons", {64*13, 0, 64, 64});
  this->res.AddSubImage("img.icons.sqlite",       "img.icons", {64*14, 0, 64, 64});
  this->res.AddSubImage("img.icons.git",          "img.icons", {64*15, 0, 64, 64});
  this->res.AddSubImage("img.icons.open_empty",   "img.icons", {64*5,  0, 64, 64});
  this->res.AddSubImage("img.icons.open_dir",     "img.icons", {64*10, 0, 64, 64});
  this->res.AddSubImage("img.icons.info",         "img.icons", {64*12, 0, 64, 64});
  this->res.AddSubImage("img.icons.error",        "img.icons", {64*2, 0, 64, 64});
  this->res.AddSubImage("img.icons.warning",      "img.icons", {64*8, 0, 64, 64});
  this->res.AddSubImage("img.icons.home",         "img.icons", {64*16, 0, 64, 64});
  this->res.AddSubImage("img.icons.settings",     "img.icons", {64*17, 0, 64, 64});
  // Lucide icons, see assets/icons-src/README.md
  this->res.AddSubImage("img.icons.outline",      "img.icons", {64*18, 0, 64, 64});
  this->res.AddSubImage("img.icons.debugger",     "img.icons", {64*19, 0, 64, 64});
  this->res.AddSubImage("img.icons.agent",        "img.icons", {64*20, 0, 64, 64});
  this->res.AddSubImage("img.icons.pull_request", "img.icons", {64*21, 0, 64, 64});
  this->res.AddSubImage("img.icons.roadmap",      "img.icons", {64*22, 0, 64, 64});
  this->res.AddSubImage("img.icons.panel",        "img.icons", {64*23, 0, 64, 64});
  this->res.AddSubImage("img.icons.kanban",       "img.icons", {64*24, 0, 64, 64});
  this->res.AddSubImage("img.icons.issues",       "img.icons", {64*25, 0, 64, 64});
  this->res.AddSubImage("img.icons.preview",      "img.icons", {64*26, 0, 64, 64});
  this->res.AddSubImage("img.icons.lessons",      "img.icons", {64*27, 0, 64, 64});
  this->res.AddSubImage("img.icons.up",           "img.icons", {64*28, 0, 64, 64});
  this->res.AddSubImage("img.icons.down",         "img.icons", {64*29, 0, 64, 64});

  this->res.AddImage("img.logo", "assets/logo.png");
  this->res.Load(this->sdl_renderer);
  this->focus = FocusManager::Create();
  this->app->editor_controller.SetResources(this->res.pack);
  this->app->editor_controller.SetExtensionRegistry(this->app->ext_registry);

  this->pixel_ratio = SDL_GetWindowPixelDensity(this->sdl_window);
  if (this->pixel_ratio <= 0.0f) this->pixel_ratio = 1.0f;
  this->scale = this->app->config.ui_scale * this->pixel_ratio;
  this->font_scale = 1.0;

  TermColorscheme term_colorscheme = {};
  auto term_colorscheme_result = this->app->config.GetTermColorscheme();
  if (std::holds_alternative<Config::Error>(term_colorscheme_result)) {
    Doctor::LogWarning("Error loading colorscheme for terminal: %s", std::get<Config::Error>(term_colorscheme_result).c_str());
  } else {
    term_colorscheme = std::get<TermColorscheme>(term_colorscheme_result);
  }

  // A desktop window's shells are in its panes (see RedactorApp).
  if (!this->app->desktop_mode) this->CreateTerminal();

  SDL_SetWindowHitTest(this->sdl_window, HitTest, this);

  this->cursor_default.Reset(SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT));
  this->cursor_ew_resize.Reset(SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE));
  this->cursor_ns_resize.Reset(SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE));
  this->cursor_text.Reset(SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT));
  this->cursor_pointer.Reset(SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER));
#if defined(__ANDROID__)
  this->show_accessory_bar = true;
#endif
}

void RedactorWindow::ToggleAccessoryBar()
{
  this->show_accessory_bar = !this->show_accessory_bar;
}

void RedactorWindow::PutAccessoryBar(UiBuilder &ui)
{
  ::PutAccessoryBar(*this, ui);
}

void RedactorWindow::HandleAccessoryKey(SDL_Keycode key, const char *text)
{
  SDL_Keymod mod = SDL_KMOD_NONE;
  if (this->accessory_ctrl_latched) {
    mod = (SDL_Keymod)(mod | SDL_KMOD_CTRL);
    this->accessory_ctrl_latched = false;
  }
  if (this->accessory_alt_latched) {
    mod = (SDL_Keymod)(mod | SDL_KMOD_ALT);
    this->accessory_alt_latched = false;
  }
  if (this->accessory_shift_sticky) {
    mod = (SDL_Keymod)(mod | SDL_KMOD_SHIFT);
  }

  if (text && (!mod || (mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT)) == 0)) {
    SDL_Event ev = {};
    ev.type = SDL_EVENT_TEXT_INPUT;
    ev.text.windowID = SDL_GetWindowID(this->sdl_window);
    ev.text.text = text;
    this->Event(ev);
  } else if (key != SDLK_UNKNOWN) {
    SDL_Event ev = {};
    ev.type = SDL_EVENT_KEY_DOWN;
    ev.key.windowID = SDL_GetWindowID(this->sdl_window);
    ev.key.key = key;
    ev.key.mod = mod;
    ev.key.down = true;
    this->Event(ev);

    ev.type = SDL_EVENT_KEY_UP;
    ev.key.down = false;
    this->Event(ev);
  }
}

void RedactorWindow::IndexWorkspaceForAi(const std::string &root_path)
{
  Doctor::LogInfo("AI Search: Starting background indexing of %s", root_path.c_str());
  // The app, not this window: the window may close before the task runs.
  // (The app's llm_service outlives the pool's workers, see RedactorApp.)
  ContextRetriever *retriever = &this->app->llm_service.retriever;
  this->app->job_pool.Enqueue([retriever, root_path]() {
    retriever->IndexDirectory(root_path);
    Doctor::LogInfo("AI Search: Indexing finished: %zu chunks (%zu files) indexed.",
                    retriever->GetChunkCount(), retriever->GetIndexedFileCount());
  });
}

RedactorWindow::~RedactorWindow()
{
  if (this->app) {
    // A SQLite prompt nobody answered: the plugin asks again from another window.
    for (const CapabilityConsent &c : this->capability_consents) {
      if (c.cap == Capability::SQLITE) this->app->ext_host.consent.Withdraw(c.plugin, c.cap);
    }
    this->app->ext_host.ForgetWindow(this);
  }
  if (this->app && this->app->lsp_service) {
    this->app->lsp_service->CancelRequests(&this->symbol_picker);
    this->app->lsp_service->CancelRequests(&this->outline);
  }

  // Clean up editors that are only referenced by this window.
  // They hold ResourcePack& references to our res.pack which is about to
  // be destroyed, so they must be removed first.
  {
    // Collect editor indices unique to this window (not in any other window)
    std::set<int> my_tabs;
    for (auto *leaf : dock.GetAllLeaves()) {
      for (int tab_idx : leaf->tabs) my_tabs.insert(tab_idx);
    }
    
    std::vector<int> orphaned;
    for (int tab_idx : my_tabs) {
      bool still_referenced = false;
      for (auto &win : app->windows) {
        if (!win || win.get() == this || win->pending_close) continue;
        for (auto *leaf : win->dock.GetAllLeaves()) {
          if (std::find(leaf->tabs.begin(), leaf->tabs.end(), tab_idx) != leaf->tabs.end()) {
            still_referenced = true;
            break;
          }
        }
        if (still_referenced) break;
      }
      if (!still_referenced) {
        orphaned.push_back(tab_idx);
      }
    }

    // Sort descending so we can erase from back to front without invalidating earlier indices
    std::sort(orphaned.begin(), orphaned.end(), std::greater<int>());
    for (int idx : orphaned) {
      if (idx >= 0 && idx < (int)app->editor_controller.editors.size()) {
        app->editor_controller.editors.erase(app->editor_controller.editors.begin() + idx);
        // Shift indices in all surviving windows
        for (auto &win : app->windows) {
          if (!win || win.get() == this) continue;
          auto leaves = win->dock.GetAllLeaves();
          for (auto *leaf : leaves) {
            for (auto &t : leaf->tabs) {
              if (t > idx) t--;
            }
            if (leaf->editor_index > idx) {
              leaf->editor_index--;
            }
          }
        }
      }
    }
  }

  // If editor_controller.res points to our ResourcePack, redirect it
  // to a surviving window's ResourcePack (or nullptr if none remain).
  if (app->editor_controller.res == &this->res.pack) {
    app->editor_controller.res = nullptr;
    for (auto &win : app->windows) {
      if (win && win.get() != this && !win->pending_close) {
        app->editor_controller.res = &win->res.pack;
        break;
      }
    }
  }

  terminals.clear();
  terminal_ui = nullptr;

  // Destroy resources that depend on the renderer before destroying it:
  // ResourcePack frees SDL_Textures and TTF_Fonts.
  res.Destroy();

  cursor_default.Reset();
  cursor_ew_resize.Reset();
  cursor_ns_resize.Reset();
  cursor_text.Reset();
  cursor_pointer.Reset();

  gfx.Release();
  TTF_DestroyRendererTextEngine(sdl_textengine);
  SDL_DestroyRenderer(sdl_renderer);
  SDL_DestroyWindow(sdl_window);
}


auto RedactorWindow::Frame() -> SDL_AppResult
{
  Doctor::ProfileScope _profile("Frame");
  
  CloseExitedTerminalTabs(*this);
  if (!this->pending_close_leaves.empty()) {
    uint64_t active = this->dock.active_leaf_id;
    for (uint64_t leaf_id : this->pending_close_leaves) {
      this->dock.CloseLeaf(leaf_id);
    }
    this->pending_close_leaves.clear();
    // CloseLeaf makes the first pane the active one: not when it was another
    // pane that closed (a shell that exited in the background).
    if (DockNode *node = this->dock.FindNode(active); node && node->IsLeaf()) this->dock.active_leaf_id = active;
  }

  // Terminal mode closes a tab when its shell exits (instead of offering a
  // restart), and the window with the last one.
  if (this->app->terminal_only) {
    for (size_t i = this->terminals.size(); i-- > 0;) {
      if (this->terminals[i]->m_tty.HasExited(nullptr)) this->CloseTerminal(i);
    }
    if (this->terminals.empty()) {
      RequestCloseWindow(*this);
    } else {
      this->layout.show_term = true;
      this->terminal_ui->is_focused = true;
    }
  }

  s_tooltip_regs.clear();
  // Ensure editor creation during this frame uses this window's ResourcePack
  this->app->editor_controller.SetResources(this->res.pack);
  // This window's own: its PR list, its git state, the plugin answers to
  // requests made in it, its panel, its terminals. What the whole app shares
  // is pumped once a frame by RedactorApp::PumpServices.
  this->pr_view.Tick(*this);
  this->app->ext_host.PumpGithub(this);
  this->PollGitInfo();
  this->app->ext_host.PumpGit(this);
  this->app->ext_host.PumpTasks(this);
  bool panel_shown = this->sidebar_view == SidebarViewKind::PLUGIN_PANEL && this->layout.show_sidebar_panel;
  this->app->ext_host.RenderShownPanel(this, panel_shown ? this->plugin_panel : std::string());
  this->PumpTerminals();
  FlushOpenFileQueue(*this);
  // Commands given with --command, once the first frame is up.
  if (!this->app->startup_commands.empty()) {
    std::vector<std::string> cmds = std::move(this->app->startup_commands);
    this->app->startup_commands.clear();
    CommandContext ctx(*this);
    for (const auto &cmd_id : cmds) {
      this->app->commands.Execute(cmd_id, ctx);
    }
  }
  // Files made, moved or removed outside the editor: a terminal, an agent, git.
  if (this->file_watcher.Poll(SDL_GetTicks())) {
    this->app->FilesChanged();
    this->app->disk_check_due = true; // a file written by renaming over it, or removed
  }
  if (this->file_tree.has_value() && this->file_tree_generation != this->app->files_generation) {
    this->file_tree->Refresh();
    WatchFileTree(*this);
  }
  this->file_tree_generation = this->app->files_generation;
  this->UpdateSymbolPicker();
  this->UpdateOutline();
  this->UpdateReferencesView();
  this->UpdateCodeActionLightbulb();

  Editor *cur_ed = this->GetEditor();
  std::string cur_active_path = (cur_ed && cur_ed->file_target.is_file) ? cur_ed->file_target.filename : "";
  if (cur_active_path != this->last_active_document_path) {
    this->last_active_document_path = cur_active_path;
    ScriptHost::DispatchDocumentEvent(ScriptHost::DocumentEventKind::DID_CHANGE_ACTIVE, cur_active_path);
  }

  // The current editor's language-server answers (each editor keeps its
  // own until it's current again).
  if (auto *ed = this->GetEditor()) {
    if (ed->lsp_references) {
      auto refs = std::move(*ed->lsp_references);
      ed->lsp_references = std::nullopt;
      if (!refs.empty()) {
        std::string symbol = ed->GetWordAtCursor();
        std::vector<ReferenceHit> hits;
        hits.reserve(refs.size());
        for (const auto &ref : refs) {
          std::string line_snippet;
          if (ed->IsFile(ref.path)) {
            if (ref.line >= 0 && ref.line < (I64)ed->buffer.lines.size()) {
              line_snippet = ed->buffer.lines[ref.line].data;
            }
          } else {
            auto f = FS::ReadRawFileString(ref.path);
            if (f.has_value()) {
              Buffer temp_buf;
              temp_buf.Insert({0, 0}, *f);
              if (ref.line >= 0 && ref.line < (I64)temp_buf.lines.size()) {
                line_snippet = temp_buf.lines[ref.line].data;
              }
            }
          }
          ReferenceHit hit;
          hit.path = ref.path;
          hit.line = (int)ref.line + 1;
          hit.column = (int)ref.column;
          hit.length = (int)symbol.size();
          hit.text = std::move(line_snippet);
          hits.push_back(std::move(hit));
        }
        this->ShowReferences(symbol, std::move(hits));
      }
    }

    if (ed->lsp_code_actions) {
      auto actions = std::move(*ed->lsp_code_actions);
      ed->lsp_code_actions = std::nullopt;
      if (!actions.empty()) {
        this->lsp_code_actions.actions = std::move(actions);
        this->lsp_code_actions.selected = 0;
        this->lsp_code_actions.open = true;
      }
    }

    if (ed->lsp_rename) {
      LspWorkspaceEdit ws = std::move(*ed->lsp_rename);
      ed->lsp_rename = std::nullopt;
      this->ApplyWorkspaceEdit(ws);
    }

    // Last: opening the target can replace ed's tab.
    if (ed->lsp_goto) {
      LspDefinitionResult def = std::move(*ed->lsp_goto);
      ed->lsp_goto = std::nullopt;
      if (!def.path.empty()) {
        this->PushNavLocation();
        TryOpenFile(*this, def.path);
        if (auto *new_ed = this->GetEditor()) {
          new_ed->cursor_a = { (int)def.line, (int)def.column };
          new_ed->cursor_b = new_ed->cursor_a;
          new_ed->CenterScrollToCursor();
        }
      }
    }
  }

  CloseFinishedReviews(*this->app);
  AgentTick(*this);
  Uint64 now = SDL_GetTicks();
  if (now - this->app->last_autosave_time > 5000) {
    this->app->crash_recovery.SaveDirtyBuffers(this->app->editor_controller);
    this->app->last_autosave_time = now;
  }

  auto [output_w, output_h] = this->GetOutputSize();
  if (this->gfx.target_w != output_w || this->gfx.target_h != output_h) {
    this->gfx.Resize();
  }

  // The UI is built in fixed base units, so measure with the layout fonts (size
  // 20). Switching phases, rather than resizing one font back and forth, keeps
  // each font's glyph cache intact from frame to frame.
  this->res.pack.SetFontPhase(FontPhase::LAYOUT);
  this->res.pack.SetLayoutFontSize("font.terminal", this->app->config.terminal_font_size * this->terminal_font_scale);
  for (const char *id : {"font.terminal.bold", "font.terminal.italic", "font.terminal.bold_italic"}) {
    this->res.pack.SetLayoutFontSize(id, this->app->config.terminal_font_size * this->terminal_font_scale);
  }
  this->res.pack.SetLayoutFontSize("font.filetree", 15.0f * this->GetSidebarZoom(SidebarViewKind::FILE_TREE));
  this->res.pack.SetLayoutFontSize("font.sidebar", 20.0f * this->GetSidebarZoom(this->sidebar_view));
  this->res.pack.SetLayoutFontSize("font.sidebar.small", 15.0f * this->GetSidebarZoom(this->sidebar_view));

  this->focus.Clear();

  // Apply a screen-reader "activate" as a synthetic click this frame, so the AT
  // runs the same path a mouse click would. A real click this frame wins.
  if (this->focus.clicked_element_hash == 0) {
    U64 a11y_activate = 0;
    if (this->a11y.TakeActivation(&a11y_activate)) {
      this->focus.clicked_element_hash = a11y_activate;
      this->focus.pressed_element_hash = a11y_activate;
    }
  }

  UpdateTabDrag(*this);

  UiBuilder ui = UiBuilder::BeginRoot(&this->focus, &this->res.pack, output_w/this->scale, output_h/this->scale, &this->ui_arena);
    ui.BeginScreen();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    if (!this->app->embed) {
      ui.SetPadding(1, 1);
      ui.SetBorder(0x444444FF);
    }
    ui.BeginColumn();
      ui.SetColor(0x333333FF);
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

      if (this->app->embed) {
        PutEditorArea(*this, ui);
        ::PutAccessoryBar(*this, ui);
      } else if (this->app->terminal_only) {
        PutTerminalArea(*this, ui);
        ::PutAccessoryBar(*this, ui);
      } else if (this->app->agent_only && !this->GetEditor()) {
        this->layout.agent_only_panel_rect = {};
        DrawAgentPanel(*this, ui);
      } else if (this->app->agent_only) {
        // A file or an edit to review is open (from the panel's links, or an
        // edit the agent asks permission for): show it beside the panel. The
        // panel stays on the right, where its tab bar keeps the window buttons.
        ui.BeginRow();
          ui.SetColor(0x222222FF);
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          ui.BeginColumn();
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
            PutEditorArea(*this, ui);
          ui.End();
          ui.BeginColumn();
            ui.SetID("agent_only_panel");
            ui.SetDims(ui.DimPx(AgentOnlyPanelWidth(*this)), ui.DimProp(1.0f));
            ui.SetColor(0x333333FF);
            ui.SetBorder(0, 0, 0x444444FF, 0);
            DrawAgentPanel(*this, ui);
          ui.End();
        ui.End();
      } else {
        if (!this->app->desktop_mode) PutTitleBar(*this, ui);

        // The sidebar goes left of the editor, or right of it when the setting says so.
        auto put_editor = [&]() {
          ui.BeginColumn();
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
            PutEditorArea(*this, ui);
            PutTerminalArea(*this, ui);
            ::PutAccessoryBar(*this, ui);
            PutStatusBar(*this, ui);
          ui.End();
        };
        ui.BeginRow();
          ui.SetColor(0x222222FF);
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          if (this->app->config.sidebar_side == "right") {
            put_editor();
            PutSidebar(*this, ui, this->sidebar_view);
          } else {
            PutSidebar(*this, ui, this->sidebar_view);
            put_editor();
          }
        ui.End();
      }
    ui.End();

    PutCompletions(*this, ui);
    PutMenuBarDropdown(*this, ui);
    PutContextMenu(*this, ui);
    PutPopups(*this, ui);
    PutActionMenu(*this, ui);
    PutFileSwitcher(*this, ui);
    PutSymbolPicker(*this, ui);
    PutColorPicker(*this, ui);
    PutLspModals(*this, ui);
    PutAiEditModal(*this, ui);
    PutPluginModal(*this, ui);
    PutPluginQuickPick(*this, ui);
    PutTabDragOverlay(*this, ui);
    PutToasts(*this, ui);
    PutTooltips(*this, ui);

    ui.End();
  ui.End();
  if (ui.Unbalanced()) {
    static bool reported = false;
    if (!reported) {
      reported = true;
      Doctor::LogError("UI: Begin/End calls don't pair up (open %d, stray End %d, reopened root %d)",
                       ui.open_depth, ui.stray_ends, ui.reopened_root);
    }
  }

  this->focus.clicked_element_hash = 0;
  RenderFrame(*this, ui);

  // Service pending screen-reader queries for this frame.
  this->a11y.Pump();

  if (this->app->quit) {
    this->app->quit = false;
    RequestCloseWindow(*this);
  }

  if (this->GetEditor()) {
    // is_focused only ever gets set true (via AckFocus, once a focus
    // request lands) — nothing clears it on an editor that stops being
    // the active one, so it stuck at true forever once an editor had
    // been focused at all. Invisible with a single pane on screen at a
    // time; with splits, it meant every pane you'd ever visited kept
    // showing a live blinking cursor even after switching away.
    DockNode *active_leaf = this->dock.GetActiveLeaf();
    for (DockNode *leaf : this->dock.GetAllLeaves()) {
      if (leaf == active_leaf) continue;
      if (Editor *other = this->app->editor_controller.GetEditorAt(leaf->editor_index)) {
        other->is_focused = false;
      }
    }
    this->GetEditor()->AckFocus();

    // Inform SDL IME / soft keyboard of the cursor area
    Rect cur = this->GetEditor()->GetCursorRect(this->res.pack);
    SDL_Rect sdl_rect = {
      (int)cur.x,
      (int)cur.y,
      std::max(1, (int)cur.w),
      std::max(1, (int)cur.h)
    };
    SDL_SetTextInputArea(this->sdl_window, &sdl_rect, 0);
  }

  ProcessCommands(*this);

  return SDL_APP_CONTINUE;
}


auto RedactorWindow::GetEditor() -> Editor*
{
  DockNode *leaf = this->dock.GetActiveLeaf();
  if (!leaf) return nullptr;
  if (leaf->editor_index < 0) return nullptr;
  return this->app->editor_controller.GetEditorAt(leaf->editor_index);
}

auto CommandContext::Editor() const -> ::Editor*
{
  return this->window->GetEditor();
}

OutputSize RedactorWindow::GetOutputSize() const
{
  int w = 0, h = 0;
  SDL_GetRenderOutputSize(this->sdl_renderer, &w, &h);
  return {w, h};
}


bool RedactorWindow::ScrollbarAt(F32 x, F32 y)
{
  for (auto &[hash, elem] : this->focus.elements) {
    if (elem.scrollbar.Contains(x, y)) return true;
  }
  for (DockNode *leaf : this->dock.GetAllLeaves()) {
    Editor *ed = this->app->editor_controller.GetEditorAt(leaf->editor_index);
    if (!ed) continue;
    if (ed->vscrollbar.Contains(x, y) || ed->hscrollbar.Contains(x, y)) return true;
    if (ed->IsTableShown() && (ed->Table()->vscrollbar.Contains(x, y) || ed->Table()->hscrollbar.Contains(x, y))) return true;
  }
  if (this->layout.show_term) {
    if (this->split_terminal && this->GetRightTerminal() && this->GetRightTerminal()->scrollbar.Contains(x, y)) {
      return true;
    }
    if (this->active_terminal_idx < this->terminals.size()) {
      if (this->terminals[this->active_terminal_idx]->scrollbar.Contains(x, y)) return true;
    }
  }
  return false;
}

bool RedactorWindow::IsOverAgentPanel(F32 x, F32 y) const
{
  if (this->app->agent_only) {
    const SDL_FRect &r = this->layout.agent_only_panel_rect;
    if (r.w > 0 && r.h > 0) {
      return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
    }
    auto [w, h] = this->GetOutputSize();
    return x >= 0 && x <= (F32)w && y >= 0 && y <= (F32)h;
  }
  if (!this->layout.show_sidebar || !this->layout.show_sidebar_panel || this->sidebar_view != SidebarViewKind::AGENT) {
    return false;
  }
  if (this->layout.sidebar_panel_rect.w > 0 && this->layout.sidebar_panel_rect.h > 0) {
    return x >= this->layout.sidebar_panel_rect.x &&
           x <= this->layout.sidebar_panel_rect.x + this->layout.sidebar_panel_rect.w &&
           y >= this->layout.sidebar_panel_rect.y &&
           y <= this->layout.sidebar_panel_rect.y + this->layout.sidebar_panel_rect.h;
  }
  if (this->app->config.sidebar_side == "right") {
    return x >= this->layout.sidebar_edge_x;
  } else {
    return x <= this->layout.sidebar_edge_x;
  }
}

