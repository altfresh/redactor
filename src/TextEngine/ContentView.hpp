#pragma once

#include "Basics/Math.hpp"
#include "Gfx/Graphics.hpp"
#include <SDL3/SDL.h>

struct Editor;
struct ResourcePack;

enum class ContentKind { TABLE, IMAGE, HEX, WEB };

// What an editor shows in place of its text: a table over the buffer, an
// image, a hexdump of the file, or a web page. An editor holds at most one, in
// Editor::content_view; while it is set, it draws the editor's rect and takes
// its input, and the text view behind it is neither drawn nor edited.
struct ContentView
{
  const ContentKind content_kind;

  explicit ContentView(ContentKind k) : content_kind(k) {}
  virtual ~ContentView() = default;
  ContentView(const ContentView &) = delete;
  ContentView &operator=(const ContentView &) = delete;

  virtual auto Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void = 0;
  // True when the event was used. Every event reaches the view, handled or
  // not, so keys never edit the hidden text.
  virtual auto Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool = 0;
  // The editor went to another window, whose pack this is: textures belong to a
  // window's renderer, so a view that has some makes them again there.
  virtual auto UseResources(ResourcePack &res) -> void { (void)res; }
  // A view of the editor's buffer (the table), which keeps the text's saving,
  // printing and disk sync; the others show something that isn't the buffer.
  virtual auto ShowsBuffer() const -> bool { return false; }
};

// The view if it is a T (one with `static constexpr ContentKind KIND`), else null.
template <typename T>
T *ContentViewAs(ContentView *view)
{
  return view && view->content_kind == T::KIND ? static_cast<T *>(view) : nullptr;
}
