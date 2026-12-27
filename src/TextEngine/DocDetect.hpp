#pragma once

#include "Basics/Types.hpp"
#include "Basics/RefCnt.hpp"
#include <string_view>
#include <string>
#include <vector>

enum class DocLineEndings
{
  UNKNOWN = 0,
  CR      = 1,
  LF      = 2,
  CRLF    = 3
};

enum class DocType
{
  TEXT    = 0,
  BINARY  = 1
};

enum class DocIndentStyle
{
  UNKNOWN = 0,
  SPACES  = 1,
  TABS    = 2
};

enum class DocConvDir
{
  READ,
  WRITE
};

// What a CRLF file's lines ended with when it was read, kept only when some
// ended in a lone LF. A save gives untouched lines their own ending back:
// the lines are matched to the read ones by their text, from both ends.
struct DocLineEnds
{
  std::vector<U64> hashes;   // of each line's text, as read
  std::vector<bool> lone_lf; // the line ended in LF, not CRLF
};

struct DocInfo
{
  DocType type;
  DocLineEndings line_ending;
  DocIndentStyle indent_style;
  U32 indent_size; // only for spaces, 0 if unknown
  RefCnt<const DocLineEnds> line_ends; // null unless a CRLF file has LF lines
};

// to iterate with normalized line endings
struct DocConv
{
  std::string_view doc;
  U64 idx;
  U64 line;
  U64 col;
  DocConvDir dir;
  DocLineEndings line_ending;
  bool lf_latch;
};

auto DocConvBegin(std::string_view doc, DocConvDir dir, DocLineEndings line_ending) -> DocConv;
auto DocConvNext(DocConv &conv) -> U8;

auto DocConvToStr(std::string_view doc, DocConvDir dir, DocInfo info) -> std::string;

// How much of a file's head is looked at to tell text from binary.
constexpr UZ DOC_SNIFF_BYTES = 8192;
// Whether `head`, the start of a file, isn't text: it has a NUL, or isn't
// UTF-8. A character cut off by the end of `head` doesn't count.
auto DocIsBinary(std::string_view head) -> bool;

auto DocDetect(std::string_view doc) -> DocInfo;
auto DocInfoPrint(DocInfo info) -> void;
