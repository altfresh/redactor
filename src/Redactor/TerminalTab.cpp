#include "TerminalTab.hpp"
#include "DockTree.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Redactor_Views.hpp"
#include "TextEngine/Editor.hpp"

auto TerminalView::Draw(Editor &, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void
{
  this->term->SetViewport(view, res);
  this->term->Draw(res, gfx);
}

auto TerminalView::Event(Editor &, SDL_Event &event, ResourcePack &) -> bool
{
  // The wheel scrolls the pane under the pointer, focused or not, and no other.
  if (event.type == SDL_EVENT_MOUSE_WHEEL) {
    SDL_FPoint at = {event.wheel.mouse_x, event.wheel.mouse_y};
    if (!SDL_PointInRectFloat(&at, &this->term->m_viewport)) return false;
    bool was_focused = this->term->is_focused;
    this->term->is_focused = true;
    bool used = this->term->Event(event);
    this->term->is_focused = was_focused;
    return used;
  }
  return this->term->Event(event);
}

auto TerminalViewOf(const Editor *editor) -> TerminalView *
{
  return editor ? ContentViewAs<TerminalView>(editor->content_view.get()) : nullptr;
}

auto TerminalTabTitle(const TerminalView &view) -> std::string
{
  std::string title = !view.term->m_vt.title.empty() ? view.term->m_vt.title : view.term->title;
  if (title.size() <= 40) return title;
  size_t cut = 37;
  while (cut > 0 && ((U8)title[cut] & 0xC0) == 0x80) cut--;  // not in the middle of a character
  return title.substr(0, cut) + "...";
}

void OpenTerminalTab(RedactorWindow &window)
{
  RedactorApp &app = *window.app;
  auto editor = Box<Editor>::Make(*app.lsp_service, app.hl, window.res.pack, app.ext_registry);
  editor->content_view = Box<TerminalView>::Make(window.MakeTerminal());
  editor->read_only = true;
  OpenEditorTab(window, std::move(editor));
  window.FocusPane();
}

void OpenTerminalSplit(RedactorWindow &window, DockSplitDirection direction)
{
  // An empty pane (Home) is filled, not split: that would leave it empty.
  DockNode *leaf = window.dock.GetActiveLeaf();
  if (leaf && !leaf->tabs.empty()) window.dock.Split(leaf->id, direction);
  OpenTerminalTab(window);
}

void CloseExitedTerminalTabs(RedactorWindow &window)
{
  for (DockNode *leaf : window.dock.GetAllLeaves()) {
    for (size_t i = leaf->tabs.size(); i-- > 0;) {
      TerminalView *view = TerminalViewOf(window.app->editor_controller.GetEditorAt(leaf->tabs[i]));
      // Closing a tab leaves the leaves in place: an emptied one goes next frame.
      if (!view || !view->term->is_process_exited) continue;
      // A shell that failed before anyone used it (a wrong terminal_cmd) stays,
      // saying so, instead of vanishing.
      if (view->term->exit_code != 0 && !view->term->has_input) continue;
      ForceCloseTabInstance(window, leaf->id, i);
    }
  }
}
