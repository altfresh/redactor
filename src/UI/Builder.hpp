#include "Basics/Box.hpp"
#pragma once

#include "Basics/Fnv64.hpp"
#include "Basics/StrBuf.hpp"
#include "Gfx/ResourcePack.hpp"
#include "UI/Markdown.hpp"
#include "UI/Focus.hpp"
#include "UI/Theme.hpp"
#include <vector>

struct UiDimension
{
  enum class Type
  {
    AUTO,
    PX,
    PROPORTION
  };

  Type type;
  F32 value;
};

enum class UiLayoutType
{
  ROW, COLUMN, TABLE, SCREEN
};

enum class UiOverflow
{
  NONE,
  CLIP,
  SCROLL,
};

enum class UiMediaType
{
  NONE,
  TEXT,
  IMAGE,
  WRAP_TEXT, // text broken into lines at the width its element gets (see WrapText)
  MARKDOWN,  // markdown laid out at the width its element gets (see Markdown)
};

struct UiBuilderElement
{
  UiLayoutType layout_type;
  UZ columns;
  UZ rows;
  UiDimension w;
  UiDimension h;
  UiBuilderElement *parent;
  UiBuilderElement *child;
  UiBuilderElement *last_child;
  UiBuilderElement *next;
  UZ child_count;
  F32 padding_x;
  F32 padding_y;
  F32 align_x;
  F32 align_y;
  UiOverflow overflow_x;
  UiOverflow overflow_y;
  bool no_scrollbar; // scrolls without showing a scrollbar
  bool ignore_content_size; // a proportional dimension takes only its share of the room, not its content's size on top of it

  Rgba color;

  // Border colors
  Rgba color_top;
  Rgba color_bottom;
  Rgba color_left;
  Rgba color_right;

  UiMediaType media_type;
  F32 media_size;
  F32 wrap_width = 0; // WRAP_TEXT, MARKDOWN: the width its lines are broken to, updated by layout
  UZ markdown_index = 0; // MARKDOWN: its document in UiBuilderResult::markdown_docs
  std::string_view id;
  std::string_view resource;
  std::string_view text;

  U64 hash;
};

constexpr UZ UI_BUILDER_CHUNK_SIZE = 1024;

struct UiBuilderChunk
{
  UiBuilderElement elements[UI_BUILDER_CHUNK_SIZE];
  Box<UiBuilderChunk> next;
};

// Reusable linear arena for UI elements and temporary layout strings.
// Eliminates per-frame allocation churn by retaining chunks across frames.
struct UiArena
{
  Box<UiBuilderChunk> chunks;
  UiBuilderChunk *current_chunk = nullptr;
  UZ current_chunk_idx = 0;
  StrBuf strbuf;
  UZ element_count = 0;

  UiArena() = default;
  ~UiArena();

  UiArena(UiArena &&other) noexcept;
  UiArena &operator=(UiArena &&other) noexcept;
  UiArena(const UiArena &) = delete;
  UiArena &operator=(const UiArena &) = delete;

  void EnsureInitialized();
  void Reset();
  void Destroy();
};

// A MARKDOWN element's document, and the folder its images' relative paths
// are in (empty: only absolute paths and file:// URLs show).
struct UiMarkdownSource
{
  RefCnt<const MdDoc> doc;
  std::string image_base;
};

struct UiBuilderResult
{
  UiBuilderElement *root = nullptr;
  UZ element_count = 0;
  ResourcePack *res = nullptr; // the fonts WRAP_TEXT and MARKDOWN are laid out in
  std::vector<UiMarkdownSource> markdown_docs; // the MARKDOWN elements' documents (see MdParseCached)
  UiArena owned_arena;
  UiArena *arena = nullptr;

  UiBuilderResult() = default;
  ~UiBuilderResult() = default;

  UiBuilderResult(UiBuilderResult &&other) noexcept;
  UiBuilderResult &operator=(UiBuilderResult &&other) noexcept;
  UiBuilderResult(const UiBuilderResult &) = delete;
  UiBuilderResult &operator=(const UiBuilderResult &) = delete;

  UiArena *GetArena() { return arena ? arena : &owned_arena; }
  const UiArena *GetArena() const { return arena ? arena : &owned_arena; }
  void Free();
};

struct UiBuilder
{
  ResourcePack *res = nullptr;
  FocusManager *focus = nullptr;
  UiBuilderResult result;
  UiArena *arena = nullptr;
  UiArena owned_arena;
  UiBuilderElement *current = nullptr;
  // Begin/End bookkeeping: how many elements are open (the root included),
  // and the mismatches seen, which are recovered from rather than crashing
  // or dropping what was built (see Unbalanced()).
  int open_depth = 0;
  int stray_ends = 0;    // an End() with nothing open
  int reopened_root = 0; // a Begin after the root was closed: added to the root

  // Whether this frame's Begin/End calls didn't pair up, once the root is
  // closed (open_depth 0).
  bool Unbalanced() const { return open_depth != 0 || stray_ends != 0 || reopened_root != 0; }

  UiBuilder() = default;
  ~UiBuilder() = default;

  UiBuilder(UiBuilder &&other) noexcept;
  UiBuilder &operator=(UiBuilder &&other) noexcept;
  UiBuilder(const UiBuilder &) = delete;
  UiBuilder &operator=(const UiBuilder &) = delete;

  UiArena *GetArena() { return arena ? arena : &owned_arena; }
  const UiArena *GetArena() const { return arena ? arena : &owned_arena; }

  // What the ID of an element whose parent has none starts from (see
  // UiIdScope); 0: the plain hash.
  U64 id_scope = 0;
  // The width a wrapping element starts from (WrapText, Markdown): the root's
  // width. Layout gives each one its real width and lays it out again, so this
  // is only the first guess.
  F32 wrap_width = 0;
  std::vector<UiMarkdownSource> markdown_docs; // parsed as the elements are built; moved to the result
  U64 IdSeed() const { return this->id_scope ? this->id_scope : Fnv64::HashInit(); }

  // Element creation
  static auto BeginRoot(FocusManager *focus, ResourcePack *res, F32 width, F32 height, UiArena *arena = nullptr) -> UiBuilder;
  auto BeginRow() -> void;
  auto BeginColumn() -> void;
  auto BeginTable(UZ columns, UZ rows) -> void;
  auto BeginScreen() -> void;
  auto End() -> void;

  // One offs
  auto Spring(F32 power) -> void;

  // Element properties
  auto SetPadding(F32 x, F32 y) -> void;
  auto SetDims(UiDimension w, UiDimension h) -> void;
  auto SetAlign(F32 x, F32 y) -> void;
  auto SetID(std::string_view id) -> void;
  auto SetID(IZ id) -> void;
  // Colors are the dark theme's, given for the current theme by Th(). An
  // ExactColor is used as it is.
  auto SetBorder(Rgba color_top, Rgba color_bottom, Rgba color_left, Rgba color_right) -> void;
  auto SetBorder(Rgba color) -> void;
  auto SetBorder(ExactColor color) -> void;
  auto SetColor(Rgba color) -> void;
  auto SetColor(ExactColor color) -> void;
  auto SetOverflow(UiOverflow x, UiOverflow y) -> void;
  // A scrolling element (with an ID) that stays scrolled where it was while
  // it isn't drawn: a page in a tab that's hidden and shown again.
  auto KeepScroll() -> void;
  // A scrolling element that shows no scrollbar: a one-line text input
  // scrolled to its caret.
  auto HideScrollbar() -> void;
  auto IgnoreContentSize() -> void;
  auto SetPointerCursor() -> void;
  auto InsertGap(F32 w, F32 h) -> void;

  // Focus
  auto IsHovered() -> bool;
  auto IsFocused() -> bool;
  auto IsClicked() -> bool;
  auto GetClicks() -> int;
  auto IsPressed() -> bool;

  // Dimension generators
  auto DimPx(F32 value) -> UiDimension;
  auto DimProp(F32 value) -> UiDimension;
  auto DimAuto() -> UiDimension;

  // Interaction
  auto SetInteractive(bool interactive) -> void;

  auto MediaImage(std::string_view resource, F32 size, Rgba color = 0xFFFFFFFF) -> void;
  auto MediaImage(std::string_view resource, F32 size, ExactColor color) -> void;
  auto MediaText(std::string_view resource, std::string_view text, Rgba color) -> void;
  // Text broken into lines at the width the element is given (see Layout).
  auto WrapText(std::string_view resource, std::string_view text, Rgba color) -> void;
  // Markdown laid out at the width the element is given (see Layout). Its
  // images show from files, relative paths under `image_base`.
  auto Markdown(std::string_view source, Rgba color, std::string_view image_base = {}) -> void;
  auto MediaText(std::string_view resource, std::string_view text, ExactColor color) -> void;

  auto Leak() -> UiBuilderResult;

  auto Free() -> void;
};

auto PrintElement(UiBuilderElement *element, UZ indent = 0) -> void;

// Draws a view under its own IDs while it lives: a view drawn twice in a
// frame (Settings in the sidebar and in a tab) would otherwise give both
// copies the same IDs, so a click on one toggle counted in both (flipping it
// twice) and they scrolled together.
struct UiIdScope
{
  UiBuilder &ui;
  U64 saved;

  UiIdScope(UiBuilder &builder, std::string_view name) : ui(builder), saved(builder.id_scope)
  {
    ui.id_scope = Fnv64::HashStr(ui.IdSeed(), name);
  }
  ~UiIdScope() { ui.id_scope = this->saved; }
  UiIdScope(const UiIdScope &) = delete;
  UiIdScope &operator=(const UiIdScope &) = delete;
};
