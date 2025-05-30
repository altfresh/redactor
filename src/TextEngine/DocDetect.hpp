#ifndef REDACTOR_TEXTENGINE_DOCDETECT_HPP
#define REDACTOR_TEXTENGINE_DOCDETECT_HPP

#include "Basics/Defines.hpp"
#include "Basics/PortableTypes.hpp"
#include "Basics/StrBuilder.hpp"

enum class doc_line_endings
{
    UNKNOWN = 0,
    CR      = 1, 
    LF      = 2,
    CRLF    = 3  
};

enum class doc_type
{
    TEXT    = 0,
    BINARY  = 1
};

enum class doc_indent_style
{
    UNKNOWN = 0,
    SPACES  = 1,
    TABS    = 2
};

enum class doc_conv_dir 
{
    READ,
    WRITE
};

struct doc_info
{
    doc_type Type;
    doc_line_endings LineEnding;
    doc_indent_style IndentStyle;
    u32 IndentSize; // only for spaces, 0 if unknown
};

// to iterate with normalized line endings
struct doc_conv
{
    str Doc;
    u64 Idx;
    u64 Line;
    u64 Col;
    doc_conv_dir Dir;
    doc_line_endings LineEnding;
    bool LfLatch;
};

auto DocConvBegin(str Doc, doc_conv_dir Dir, doc_line_endings LineEnding) -> doc_conv;
auto DocConvNext(doc_conv &Conv) -> u8;

auto DocConvToStr(str_builder &Bld, str Doc, doc_conv_dir Dir, doc_info Info) -> str;

auto DocDetect(str Doc) -> doc_info;
auto DocInfoPrint(doc_info Info) -> void;

#endif // REDACTOR_TEXTENGINE_DOCDETECT_HPP