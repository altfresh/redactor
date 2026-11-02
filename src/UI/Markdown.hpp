#pragma once

// Markdown for UI text (the Agent panel's replies): md4c parses it into
// blocks of styled runs, then MdLayoutDoc wraps those into lines of
// positioned segments for a given width. Measuring is passed in, so layout
// doesn't depend on fonts (or SDL) and tests can use a fixed-width measure.

#include "Basics/RefCnt.hpp"
#include "Basics/Types.hpp"
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Run styles, combinable.
enum MdStyle : U8
{
  MD_PLAIN  = 0,
  MD_BOLD   = 1,
  MD_ITALIC = 2,
  MD_CODE   = 4, // inline code, or a code block's text
  MD_LINK   = 8,
  MD_STRIKE = 16,
  // A heading's size, a two-bit field: H1-H3 are drawn larger, H4-H6 at the
  // text's size (just bold).
  MD_H1 = 1 << 5,
  MD_H2 = 2 << 5,
  MD_H3 = 3 << 5,
  MD_HEADING_SIZE = 3 << 5,
};

struct MdRun
{
  std::string text; // '\n' is a hard line break
  U8 style = MD_PLAIN;
  int link = -1;    // index into MdDoc::links
};

enum class MdBlockKind
{
  PARAGRAPH,
  HEADING,
  CODE,
  RULE,
  TABLE,
  // A paragraph that is nothing but one image, ![alt](src): drawn as the
  // image when its size is known (see MdImageSize), else as its alt text.
  IMAGE,
};

struct MdBlock
{
  MdBlockKind kind = MdBlockKind::PARAGRAPH;
  // The source line it starts on (0-based), from its first text; -1 when it
  // has none (a rule, an empty code block).
  int source_line = -1;
  int heading = 0;    // HEADING: 1-6
  int indent = 0;     // list nesting depth
  int quote = 0;      // blockquote depth
  std::string marker; // a list item's "•", "3." or "[x]", on the block's first line
  bool tight = false; // inside a tight list: no gap before it
  std::vector<MdRun> runs; // PARAGRAPH, HEADING
  std::string code;        // CODE, without the final newline
  std::string lang;        // CODE
  std::vector<std::vector<std::vector<MdRun>>> rows; // TABLE: rows of cells, the first the header
  std::string src;         // IMAGE: the image's path or URL, as written; `runs` hold its alt text
};

struct MdDoc
{
  std::vector<MdBlock> blocks;
  // Targets of links, and of inline code that looks like a file path (which
  // keeps MD_CODE's look but is clickable).
  std::vector<std::string> links;
};

auto MdParse(std::string_view text) -> MdDoc;

// MdParse, but recent sources are kept: the same text returns the same
// document (the same pointer), so a view drawn every frame parses only when
// its text changes. UI thread only.
auto MdParseCached(std::string_view text) -> RefCnt<const MdDoc>;

// Width of `text` drawn in the font for `style`.
using MdMeasure = std::function<F32(U8 style, std::string_view text)>;

enum class MdLineKind
{
  TEXT,
  CODE,       // a line of a code block: monospace, on a background
  RULE,
  TABLE_ROW,
  IMAGE,      // one line the image's size: image_w x image_h
};

struct MdSegment
{
  std::string text;
  U8 style = MD_PLAIN;
  int link = -1;
  F32 x = 0; // from the line's left edge (after indent)
  // The style from the text itself: `style` less what the block adds to all
  // of its runs (a heading's bold, a table header's).
  U8 own = MD_PLAIN;
};

struct MdLine
{
  MdLineKind kind = MdLineKind::TEXT;
  F32 indent = 0;       // left margin: list nesting
  int quote = 0;        // blockquote bars to draw in the margin
  int heading = 0;      // the line belongs to a heading of this level
  bool header_row = false;
  // A wrap or a line break: the line before it is the same text (so copying
  // joins them), unless hard_break, the text had a line break there.
  bool wrapped = false;
  bool hard_break = false;
  // TABLE_ROW, when the table is laid out in columns: where each column starts
  // (from the table's left), then the table's right edge. The same for every row.
  std::vector<F32> columns;
  F32 gap_before = 0;   // space above: the first line of a block
  int block = -1;       // the MdDoc::blocks index it comes from
  std::vector<MdSegment> segments;
  // CODE: where the text comes from, for syntax highlighting: the block (an
  // index into MdDoc::blocks), the line within its code (tabs expanded to
  // four spaces, as drawn), and the byte offset in that line a wrapped piece
  // starts at.
  int code_block = -1;
  size_t code_line = 0;
  size_t code_col = 0;
  // IMAGE: the size it's drawn at, fitted to the width, and what the drawing
  // code finds it by (MdImageExtent::id). Its one segment is the alt text
  // (what copying it gives), linked to the image.
  F32 image_w = 0, image_h = 0;
  std::string image;
};

// A code block's lines as laid out: '\r' dropped, tabs as four spaces. Byte
// offsets in MdLine::code_col refer to these.
auto MdCodeLines(std::string_view code) -> std::vector<std::string>;

struct MdLayoutStyle
{
  F32 indent_step = 18;  // per list level
  F32 quote_step = 12;   // per blockquote level (bar + space)
  F32 block_gap = 8;
  F32 code_padding = 8;  // a code block's text sits this far in from its background
  F32 cell_padding = 16; // between table columns
  F32 image_max_height = 400;
};

// The size of the image at `src` (an IMAGE block's), in layout units, when
// it's loaded; none while it isn't, or if it can't be. Null: images aren't
// drawn, and each shows as its alt text.
struct MdImageExtent
{
  F32 w = 0, h = 0;
  std::string id; // what the drawing code looks the image up by (its file's path, say)
};
using MdImageSize = std::function<std::optional<MdImageExtent>(std::string_view src)>;

auto MdLayoutDoc(const MdDoc &doc, F32 width, const MdMeasure &measure,
                 const MdLayoutStyle &style = {}, const MdImageSize &image_size = {}) -> std::vector<MdLine>;

// The font id (see the UI's font resources) a run style is drawn in.
auto MdFontId(U8 style) -> const char *;

// How tall each kind of line is when drawn.
struct MdLineHeights
{
  F32 text = 16;
  F32 code = 18;
  F32 rule = 9;
  F32 heading[4] = {}; // by level, 1-3 (index 0 unused); other levels are text
};

// Where each line's text starts when the lines are stacked top to bottom,
// after its gap above, how tall each line is, and how tall the stack is.
struct MdStack
{
  std::vector<F32> tops;
  std::vector<F32> heights;
  F32 total = 0;
};
auto MdStackLines(const std::vector<MdLine> &lines, const MdLineHeights &heights) -> MdStack;

// Plain `text` as markdown that reads the same: punctuation escaped, line
// breaks kept (as hard breaks).
auto MdEscape(std::string_view text) -> std::string;

// Whether inline code like `src/main.cpp:12` names a file (to make it a link).
auto MdLooksLikePath(std::string_view text) -> bool;

// The anchor a heading's text gets, as on GitHub: lowercase, spaces as '-',
// other punctuation dropped ("Languages inside languages!" ->
// "languages-inside-languages").
auto MdHeadingSlug(std::string_view text) -> std::string;
// The heading (an MdDoc::blocks index) a "#slug" link goes to, or -1. Like
// GitHub, a second heading with the same slug is "slug-1", a third "slug-2".
auto MdFindHeading(const MdDoc &doc, std::string_view slug) -> int;
