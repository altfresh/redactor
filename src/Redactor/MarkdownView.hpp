#pragma once

// Markdown drawn into the UI -- the Agent panel's replies, hover docs: parsed
// and laid out by UI/Markdown, cached per key (a reply, a popup), with code
// blocks colored by their language's tree-sitter grammar and links clickable.

#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include "TextEngine/MdCodeHighlight.hpp"
#include "UI/Markdown.hpp"
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct RedactorWindow;
struct UiBuilder;
struct FocusManager;
struct ResourcePack;

// A place in a reply's text: one of its laid-out lines, and a byte offset in
// that line's text (see MarkdownView::Cache::line_text).
struct MdPos
{
  int line = -1;
  size_t at = 0;

  bool operator==(const MdPos &o) const { return line == o.line && at == o.at; }
  bool operator<(const MdPos &o) const { return line != o.line ? line < o.line : at < o.at; }
};

// The text selected in a reply: from anchor to cursor, in either order.
struct MdSelection
{
  MdPos anchor, cursor; // anchor.line -1: none

  bool empty() const { return anchor.line < 0 || anchor == cursor; }
  MdPos Start() const { return anchor < cursor ? anchor : cursor; }
  MdPos End() const { return anchor < cursor ? cursor : anchor; }
};

struct MarkdownView
{
  using CodeRun = MdCodeRun;
  // A piece of a line's text as drawn: bytes [from, to) of it, in `style`.
  // Recorded by a selectable Put, for clicks on the text.
  struct Piece
  {
    U64 hash;
    int line;
    size_t from, to;
    U8 style;
    int link = -1; // MdDoc::links index, for a link's text
  };
  struct Cache
  {
    std::string text;
    F32 width = 0;
    MdDoc doc;
    std::vector<MdLine> lines;
    // Syntax colors of code blocks with a language Redactor knows: per block
    // (MdDoc::blocks index; empty for others), per code line, colored byte runs.
    std::vector<std::vector<std::vector<CodeRun>>> code_colors;
    // Each line's text as it's copied: its segments in order, a tab between
    // table cells. Offsets in MdPos and Piece refer to these.
    std::vector<std::string> line_text;
    std::vector<Piece> pieces; // as last drawn by a selectable Put
    // Its images: the folder they're found in, and the FileImages generation
    // their sizes are from.
    std::string image_base;
    U64 images_generation = 0;
  };
  std::unordered_map<U64, Cache> cache;
  // Text widths by style and text: a streaming reply is laid out again on
  // every chunk, mostly from the same words. Depends on the UI scale.
  std::unordered_map<std::string, F32> measure_cache;
  F32 measure_scale = 0;

  struct Options
  {
    Rgba color = 0xDDDDDDFF;
    // Dimmed (thinking, tool output): one gray, code blocks not colored.
    bool dim = false;
    size_t max_lines = (size_t)-1;
    // A link was clicked; null: links aren't clickable.
    std::function<void(const std::string &target)> on_link;
    // Text can be selected: its pieces are recorded, and `selection` is drawn.
    bool selectable = false;
    MdSelection selection;
    // The folder its images' relative paths are in (an image alone in its
    // paragraph is drawn from its file); empty: only absolute paths show.
    std::string image_base;
  };

  // Draws `text` wrapped to `width` (layout units). Returns how many lines it
  // has in all (max_lines may have cut some).
  auto Put(RedactorWindow &window, UiBuilder &ui, U64 key, const std::string &text, F32 width,
           const Options &options) -> size_t;
  // Lays `text` out for `key` as Put would, and returns how wide its widest
  // line is (at most `width`): for a popup that fits its content.
  auto ContentWidth(RedactorWindow &window, UiBuilder &ui, U64 key, const std::string &text, F32 width,
                    bool dim = false, std::string_view image_base = {}) -> F32;
  // About how tall Put draws it, for placing a popup before it's drawn.
  auto ContentHeight(UiBuilder &ui, U64 key, size_t max_lines = (size_t)-1) -> F32;
  // The place in `key`'s text under `point` (pixels), as last put: inside one
  // of its pieces, or with `nearest`, the closest piece's place. None if no
  // piece is there (or the text isn't selectable).
  auto PositionAt(FocusManager &focus, ResourcePack &res, U64 key, Vector2f point, bool nearest)
      -> std::optional<MdPos>;
  // The text of `key` from `sel`'s start to its end, lines joined by '\n'.
  auto SelectedText(U64 key, const MdSelection &sel) const -> std::string;
  // The same text as HTML: its styles (bold, italic, code, strike, links, and
  // the blocks' headings, code, tables and quotes) kept as elements.
  auto SelectedHtml(U64 key, const MdSelection &sel) const -> std::string;
  // How far down `key`'s text (as last put) the heading a "#slug" link
  // names starts (below the gap above it), measured like ContentHeight;
  // none if no heading has it.
  auto HeadingTop(UiBuilder &ui, U64 key, std::string_view slug) -> std::optional<F32>;

  // How wide `text` is in layout units: the layout font's width, or the drawn
  // width over `scale` if that's more, so the next segment isn't drawn over it.
  auto Measure(UiBuilder &ui, F32 scale, U8 style, std::string_view text) -> F32;
  // How wide the UI builder makes a text element: its layout font's width.
  auto ElementWidth(UiBuilder &ui, U8 style, std::string_view text) -> F32;
  static auto FontFor(U8 style) -> const char *;

  // Opens a clicked link: web and mailto addresses in the browser, a file
  // path (with an optional :line, :line:col or #Lline) in the editor. A
  // relative path is looked for under each of `bases` in turn.
  static void OpenLink(RedactorWindow &window, std::string href, const std::vector<std::string> &bases);

private:
  auto Layout(RedactorWindow &window, UiBuilder &ui, U64 key, const std::string &text, F32 width, bool dim,
              std::string_view image_base) -> Cache &;
};
