#pragma once

// The rendered view of a markdown buffer, shown in place of its text
// (Editor::show_preview): read-only, parsed and laid out by UI/Markdown when
// the text or the width changes, drawn into the editor's rect and scrolled by
// the wheel.

#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/MdCodeHighlight.hpp"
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
  // Whether `point` is over a link drawn by the last Draw.
  auto OverLink(Vector2f point) const -> bool;
  // The source line (0-based) the block at the top of the view starts on, or
  // -1 when no block there has one. As of the last Draw.
  auto SourceLineAtTop() const -> int;
  // Scrolls so the block holding source `line` is at the top: applied by the
  // next Draw, once the layout is current.
  auto ScrollToSourceLine(int line) -> void { this->pending_line = line; }

private:
  // A link's text as drawn, for clicks: the MdDoc::links index it goes to.
  struct LinkBox
  {
    Rect rect;
    int link;
  };

  U64 revision = 0; // the buffer revision the layout is for
  F32 width = -1;   // the text width the layout is for
  MdDoc doc;
  std::vector<MdLine> lines;
  MdStack stack;    // where each line sits, from the top of the document
  // Syntax colors of code blocks in a language Redactor knows: per block
  // (MdDoc::blocks index; empty for others), per code line.
  std::vector<std::vector<std::vector<MdCodeRun>>> code_colors;
  int pending_line = -1;
  std::vector<LinkBox> link_boxes; // the links drawn by the last Draw
  Vector2f mouse = {-1, -1};       // where the pointer was at the last motion: its link is highlighted

  auto Layout(Editor &editor, ResourcePack &res, F32 width) -> void;
  auto ScrollToBlock(int block) -> void;
  auto Contains(Vector2f point) const -> bool;
};
