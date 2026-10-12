#pragma once

// The rendered view of a markdown buffer, shown in place of its text
// (Editor::show_preview): read-only, parsed and laid out by UI/Markdown when
// the text or the width changes, drawn into the editor's rect and scrolled by
// the wheel.

#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include "Gfx/Graphics.hpp"
#include "UI/Markdown.hpp"
#include <SDL3/SDL.h>
#include <vector>

struct Editor;
struct ResourcePack;

struct MarkdownPreview
{
  F32 scroll = 0;     // pixels down the document, never negative
  Rect viewport = {}; // the editor's rect at the last Draw

  // Draws the buffer's markdown in `view`.
  auto Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void;
  // Input while the preview shows: the wheel scrolls, and typing is swallowed
  // so it can't change the text behind the view. True if it was used.
  auto Event(Editor &editor, SDL_Event &event) -> bool;

private:
  U64 revision = 0; // the buffer revision the layout is for
  F32 width = -1;   // the text width the layout is for
  MdDoc doc;
  std::vector<MdLine> lines;
  MdStack stack;    // where each line sits, from the top of the document

  auto Layout(Editor &editor, ResourcePack &res, F32 width) -> void;
  auto Contains(Vector2f point) const -> bool;
};
