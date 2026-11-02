#pragma once

#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/ContentView.hpp"
#include <SDL3/SDL.h>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

struct Editor;
struct ResourcePack;

// A read-only hexdump of a file, shown in place of the text for files that
// aren't text (or any file, on request). The file is read a page at a time,
// as rows are shown, so a big one is never held whole.
struct HexView : ContentView
{
  static constexpr ContentKind KIND = ContentKind::HEX;
  HexView() : ContentView(KIND) {}

  static constexpr U64 BYTES_PER_ROW = 16;
  static constexpr U64 PAGE_BYTES = 8192;
  static constexpr UZ MAX_PAGES = 64;  // pages kept; the least recently used goes

  std::string file_path;
  U64 file_size = 0;
  bool loaded = false;
  std::string error_msg;
  // The file's head isn't binary: it can be reopened as text.
  bool head_is_text = false;
  U64 bytes_read = 0;  // off the disk so far, for every page read

  // The byte cursor and the selection's other end; the selection is
  // [min, max] of the two, inclusive.
  U64 cursor = 0;
  U64 anchor = 0;
  U64 top_row = 0;

  // As last drawn: where the rows are and how big a character is.
  Rect view = {};
  F32 row_h = 0;
  F32 char_w = 0;
  bool selecting = false;  // the left button is down, dragging a selection

  struct Page
  {
    U64 index = 0;
    U64 used = 0;  // `page_clock` when last read from
    std::vector<U8> bytes;
  };
  std::vector<Page> pages;
  U64 page_clock = 0;
  std::filesystem::file_time_type last_mod_time{};
  U32 poll_counter = 0;

  // One `hexdump -C` row: the offset, 16 bytes in hex (a gap after the 8th)
  // and the bytes as ASCII, '.' for the unprintable. A short row is padded
  // so its ASCII column lines up with full rows'.
  static auto FormatRow(U64 offset, std::span<const U8> bytes) -> std::string;
  // An offset as typed: decimal, or hex after 0x. nullopt for anything else.
  static auto ParseOffset(std::string_view text) -> std::optional<U64>;

  auto Open(std::string_view path) -> bool;
  // The byte at `offset`, reading the page that holds it if it isn't kept.
  auto ByteAt(U64 offset) -> std::optional<U8>;
  auto RowCount() const -> U64;
  auto RowText(U64 row) -> std::string;
  auto SelectionSize() const -> U64;
  // Puts the cursor (and the selection) on `offset`, or on the last byte if
  // it's past it, and scrolls its row into view.
  auto GotoOffset(U64 offset) -> void;
  // Rows that fit the last drawn view (0 before it's drawn).
  auto VisibleRows() const -> U64;
  // The byte's hex cell, in window coordinates, as last drawn.
  auto CellRect(U64 offset) const -> Rect;
  // "Offset 0x10 (16): 0x41 = 65 'A'", for the status bar.
  auto StatusText() -> std::string;

  auto Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void override;
  auto Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool override;

private:
  auto GetPage(U64 index) -> const std::vector<U8> *;
  auto MoveCursor(U64 to, bool extend) -> void;
  auto ScrollToCursor() -> void;
  auto ClampTop() -> void;
  auto OffsetAt(F32 x, F32 y) const -> std::optional<U64>;
};
