#ifndef REDACTOR_TEXTENGINE_DOCDETECT_HPP
#define REDACTOR_TEXTENGINE_DOCDETECT_HPP

#include "Basics/Defines.hpp"
#include "Basics/PortableTypes.hpp"
#include "Basics/StrBuilder.hpp"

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
  Str doc;
  U64 idx;
  U64 line;
  U64 col;
  DocConvDir dir;
  DocLineEndings line_ending;
  bool lf_latch;
};

auto DocConvBegin(Str Doc, DocConvDir Dir, DocLineEndings LineEnding) -> DocConv;
auto DocConvNext(DocConv &Conv) -> U8;

auto DocConvToStr(StrBuilder &Bld, Str Doc, DocConvDir Dir, DocInfo Info) -> Str;

auto DocDetect(Str Doc) -> DocInfo;
auto DocInfoPrint(DocInfo Info) -> void;

#endif // REDACTOR_TEXTENGINE_DOCDETECT_HPP