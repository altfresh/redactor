#pragma once

#include "Basics/Math.hpp"
#include "Ext/HighlightScopes.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/FoldDetector.hpp"
#include "TextEngine/MdTableParser.hpp"
#include "TextEngine/Diff.hpp"
#include "TextEngine/Decoration.hpp"
#include "UI/Scrollbar.hpp"
#include <set>
#include <optional>

#define LINE_NUMBER_PADDING 10
// Width of the gutter strip reserved for the DAP breakpoint dot / execution
// pointer, drawn at the very left of the gutter — before the fold column —
// so the two never overlap on a line that is both a breakpoint and a fold
// start.
#define BREAKPOINT_COLUMN_W 14
// Width of the gutter strip reserved for the fold/collapse chevron, drawn to
// the left of the line numbers so it never overlaps code text. Shared with
// Editor.cpp's click hit-testing, which must stay in sync with this layout.
#define FOLD_COLUMN_W 16

struct TextView
{
  F32 scroll;
  F32 scroll_x;
};

struct TextSeg
{
  BufferRange range;
  Rgba color;
  // Weight/shape of the run: bit 0 bold, bit 1 italic (see SegStyleBits). 0 is
  // the regular face, which is almost every run, so it is kept out of the way.
  U8 style = 0;
};

struct TextLine
{
  enum class Style {
    DEFAULT,
    REMOVED,
    ADDED,
    FILE_HEADER,
  };

  Style style;
  std::vector<TextSeg> segments;
};

// Layer overlay segments on top of base segments, preserving base colors outside overlays
auto OverlaySegments(const std::vector<TextSeg> &base, const std::vector<TextSeg> &overlays) -> std::vector<TextSeg>;

struct CursorMappingResult
{
  bool is_out_of_bounds;
  BufferCurs cursor;
};

struct WrapRow
{
  I32 logical_line;
  I32 start_col;
  I32 end_col;
  F32 y;
};

// The width of the widest line, kept across frames. Measuring it shapes every line
// of the buffer, which is far too slow to redo each frame for a large file (a
// 20,000-line file took ~190 ms per frame, all of it here), so it is recomputed only
// when the text or the font changes. TextViewInfo itself is rebuilt every frame, so
// its own per-instance cache can't do this; the Editor owns one of these.
struct MaxLineWidthCache
{
  bool valid = false;
  U64 buffer_revision = 0;
  const void *font = nullptr;
  F32 font_size = 0;
  F32 width = 0;
  I32 tab_width = 0;
};

// The rows word wrap makes of the text, kept across frames like
// MaxLineWidthCache: making them goes over every line, and several views a
// frame ask.
struct WrapRowsCache
{
  bool valid = false;
  U64 buffer_revision = 0;
  const void *font = nullptr;
  F32 font_size = 0;
  I32 tab_width = 0;
  F32 max_w = 0;
  F32 line_height = 0;
  bool word_wrap = false;
  std::vector<WrapRow> rows;
};

struct TextViewInfo
{
  std::string_view font_id;
  F32              scroll;
  F32              scroll_x;
  Rect             view_box;
  Buffer           &buffer;
  BufferCurs       cursor_a;
  BufferCurs       cursor_b;
  bool is_focused;
  bool word_wrap = false;
  bool is_markdown = false; // enables rich visual decorations for .md files
  const HighlightScopes &hl;
  const std::vector<TextLine> &lines;
  const std::vector<MdTableBlock> *md_tables = nullptr; // optional, set for .md files

  // Code folding — nullptr when not used
  const std::vector<FoldRange> *fold_ranges  = nullptr;
  const std::set<I32>          *folded_lines = nullptr;

  // Merge conflict markers — nullptr when not used
  const std::vector<struct ConflictBlock> *conflict_blocks = nullptr;

  // Resolvable hunks (merge conflicts, or a review's proposed changes) —
  // nullptr when not used. Draw() fills review_hits with the controls it
  // drew, for click handling; is_review adds the Save/Discard bar.
  const std::vector<struct ReviewHunk> *review_hunks = nullptr;
  std::vector<struct ReviewHit> *review_hits = nullptr;
  bool is_review = false;
  bool show_hunk_controls = true; // false: tint hunk lines only
  bool compact_hunk_controls = false; // in a merge view: only what » / « don't cover

  // LLM Ghost Text Completion
  std::string_view ghost_text = "";
  BufferCurs       ghost_cursor = {0, 0};

  // IME preedit (composition) text, shown at the caret while composing before it
  // commits. Empty when not composing.
  std::string_view preedit_text = "";
  BufferCurs       preedit_cursor = {0, 0};

  // Bracket Matching Highlight
  std::optional<BufferCurs> matching_bracket_a = std::nullopt;
  std::optional<BufferCurs> matching_bracket_b = std::nullopt;

  // LSP Diagnostics Underlines
  const std::vector<struct LspDiagnostic> *diagnostics = nullptr;
  // Uses of the symbol under the cursor (documentHighlight), behind the text
  const std::vector<struct LspHighlight> *symbol_highlights = nullptr;
  // LSP Inlay Hints
  const std::vector<struct LspInlayHint> *inlay_hints = nullptr;
  // Extension decorations (line backgrounds, gutter icons, virtual text, inlay hints)
  const std::vector<Decoration> *decorations = nullptr;
  // Misspelled words, underlined with a squiggle (spellcheck)
  const std::vector<struct SpellMark> *spell_marks = nullptr;

  // Multi-cursor support
  const std::vector<CursorPair> *extra_cursors = nullptr;

  // Live Git Diff Gutter Change Indicators
  const std::vector<GutterDiffKind> *gutter_diffs = nullptr;
  // Window-space mouse position (−1 when the view isn't hovered), so the change
  // strip can light up as a revert target under the cursor.
  Vector2f hover_pos = {-1.0f, -1.0f};
  // Line (0-based) that should show a quick-fix lightbulb in its gutter, or −1.
  I32 code_action_line = -1;

  // DAP Breakpoints & Execution Pointer
  const std::vector<int> *breakpoints = nullptr;
  // Bookmarked lines (0-based) — nullptr when not used
  const std::set<I32> *bookmarks = nullptr;
  int execution_line = -1; // 1-indexed stopped line, or -1

  // Block cursor (for Vim normal/visual modes)
  bool is_block_cursor = false;

  // Faint marks over spaces and tabs, and a guide at the left edge of each
  // level of indentation. indent_unit is how many columns a level is.
  bool show_whitespace = false;
  bool show_indent_guides = false;
  I32 indent_unit = 4;
  // A large file (Editor::is_large_file): line widths (for the scroll range
  // and word wrap) are counted in cells of the font rather than measured.
  bool large_file = false;

  // Optional cross-frame cache for MaxLineWidth; nullptr means no caching beyond
  // this struct's own lifetime.
  MaxLineWidthCache *max_line_width_cache = nullptr;
  // The same for GetWrapRows.
  WrapRowsCache *wrap_rows_cache = nullptr;

  // The scrollbars Draw() lays out and draws, kept by the owner for the mouse;
  // nullptr: none.
  Scrollbar *vscrollbar = nullptr;
  Scrollbar *hscrollbar = nullptr;


  void Draw(GfxBuilder &builder, ResourcePack &res);
  auto Map(ResourcePack &res, Vector2f point) -> CursorMappingResult;
  auto Height(ResourcePack &res) -> F32;
  auto MaxLineWidth(ResourcePack &res) -> F32;
  auto MaxScrollX(ResourcePack &res) -> F32;
  // How far down it scrolls: until the last line is at the top.
  auto MaxScrollY(ResourcePack &res) -> F32;
  auto CursorRect(ResourcePack &res, BufferCurs cursor) -> Rect;
  auto KeepCursorInViewport(ResourcePack &res) -> void;

  // Per-frame caches (computed lazily, valid for the lifetime of this struct)
  mutable std::optional<std::vector<WrapRow>> _wrap_cache = std::nullopt;
  mutable std::optional<F32> _max_line_width_cache = std::nullopt;

  auto GetWrapRows(ResourcePack &res, F32 max_w, F32 line_height) const -> const std::vector<WrapRow>&;
  auto GetMaxLineWidth(ResourcePack &res) -> F32;
};
