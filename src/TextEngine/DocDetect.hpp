#pragma once

#include "Basics/Types.hpp"
#include <string_view>
#include <string>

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

struct DocInfo
{
  DocType type;
  DocLineEndings line_ending;
  DocIndentStyle indent_style;
  U32 indent_size; // only for spaces, 0 if unknown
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
