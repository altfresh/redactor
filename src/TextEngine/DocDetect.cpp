#include "DocDetect.hpp"
#include <cassert>
#include <cstdio>

static auto TryGetCh(str Doc, usz Idx) -> u8
{
    if (Idx >= Doc.Size)
        return 0;
    return Doc.Data[Idx];
}

auto IsBinaryChar(u8 ch) -> bool
{
    return(ch == 0 || ch == 0x7F);
}

auto DocConvBegin(str Doc, doc_conv_dir Dir, doc_line_endings LineEnding) -> doc_conv
{
    doc_conv It = {};
    It.Dir = Dir;
    It.LineEnding = LineEnding;
    It.Doc = Doc;
    return It;
}

auto DocConvNext(doc_conv &Conv) -> u8
{
    if (Conv.Idx >= Conv.Doc.Size) {
        return 0;
    }

    u8 ch = Conv.Doc.Data[Conv.Idx];

    if (Conv.Dir == doc_conv_dir::WRITE) {
        if (Conv.LfLatch) {
            Conv.LfLatch = false;
            Conv.Idx++;
            Conv.Line++;
            Conv.Col = 0;
            return '\n';
        }

        if (ch == '\n' && Conv.LineEnding != doc_line_endings::UNKNOWN) {
            switch (Conv.LineEnding) {
            case doc_line_endings::CRLF:
                Conv.LfLatch = true;
                return '\r';
            case doc_line_endings::UNKNOWN:
            case doc_line_endings::LF:
                Conv.Idx++;
                Conv.Line++;
                Conv.Col = 0;
                return '\n';
            case doc_line_endings::CR:
                Conv.Idx++;
                Conv.Line++;
                Conv.Col = 0;
                return '\r';
            }
        } else {
            Conv.Idx++;
            Conv.Col++;
            return ch;
        }
    } else {
        if (ch == '\r' && Conv.LineEnding == doc_line_endings::CRLF) {
            Conv.Idx++;
            Conv.Line++;
            Conv.Col = 0;
            // greedy failsafe: if LF isn't present after CR, assume there's a new line anyway
            if (Conv.Idx < Conv.Doc.Size && Conv.Doc.Data[Conv.Idx] == '\n') {
                Conv.Idx++;
            }
            return '\n';
        } else if (ch == '\r' && Conv.LineEnding == doc_line_endings::CR) {
            Conv.Idx++;
            Conv.Line++;
            Conv.Col = 0;
            return '\n';
        } else if (ch == '\n' && Conv.LineEnding == doc_line_endings::LF) {
            Conv.Idx++;
            Conv.Line++;
            Conv.Col = 0;
            return '\n';
        }
        
        Conv.Idx++;
        Conv.Col++;
        return ch;
    }

    assert(false);

    return 0;
}

auto DocConvToStr(str_builder &Bld, str Doc, doc_conv_dir Dir, doc_info Info) -> str
{
    doc_conv Conv = DocConvBegin(Doc, Dir, Info.LineEnding);
    u8 ch;
    while ((ch = DocConvNext(Conv))) {
        Bld.Append(ch);
    }
    return Bld.ToStr();
}

auto DocDetect(str Doc) -> doc_info
{
    doc_info Info = {};

    // Detect if binary
    for (usz i = 0; i < Doc.Size; i++) {
        if (IsBinaryChar(Doc.Data[i])) {
            Info.Type = doc_type::BINARY;
            return(Info);
        }
    }

    // Detect line endings
    for (usz i = 0; i < Doc.Size; i++) {
        if (TryGetCh(Doc, i) == '\r' && TryGetCh(Doc, i+1) == '\n')  {
            Info.LineEnding = doc_line_endings::CRLF;
            break;
        } else if (TryGetCh(Doc, i) == '\r') {
            Info.LineEnding = doc_line_endings::CR;
            break;
        } else if (TryGetCh(Doc, i) == '\n') {
            Info.LineEnding = doc_line_endings::LF;
            break;
        }
    }

    // Detect indentation style
    doc_conv Conv = DocConvBegin(Doc, doc_conv_dir::READ, Info.LineEnding);
    u8 ch;

    bool IsLineStart = true;
    // tracking deltas
    usz SpaceStreak1 = 0;
    usz SpaceStreak2 = 0;
    usz Tabs = 0;
    constexpr usz SPACE_MAX = 32;
    usz Spaces[SPACE_MAX] = {};

    while ((ch = DocConvNext(Conv))) {
        if (ch == '\n') {
            usz Delta = llabs((i64)SpaceStreak1-(i64)SpaceStreak2);
            if (Delta < SPACE_MAX) {
                Spaces[Delta]++;
            }
            SpaceStreak2 = SpaceStreak1;
            SpaceStreak1 = 0;

            IsLineStart = true;
        } else if (ch != ' ' && ch != '\t') {
            IsLineStart = false;
        } else if (IsLineStart) {
            if (ch == '\t') {
                Tabs++;
            } else if (ch == ' ') {
                SpaceStreak1++;
            }
        }
    }

    usz SpaceMax = 0, SpaceMaxIdx = 0;
    for (usz i = 1; i < SPACE_MAX; i++) {
        if (Spaces[i] > SpaceMax) {
            SpaceMaxIdx = i;
            SpaceMax = Spaces[i];
        }
    }

    if (Tabs > SpaceMax) {
        Info.IndentStyle = doc_indent_style::TABS;
    } else if (SpaceMaxIdx > 0) {
        Info.IndentStyle = doc_indent_style::SPACES;
        Info.IndentSize = SpaceMaxIdx;
    } else {
        Info.IndentStyle = doc_indent_style::UNKNOWN;
    }

    return(Info);
}

auto DocInfoPrint(doc_info Info) -> void
{
    printf("DocInfo:");
    switch (Info.LineEnding) {
    case doc_line_endings::CR:
        printf("    LineEnding: CR");
        break;
    case doc_line_endings::LF:
        printf("    LineEnding: LF");
        break;
    case doc_line_endings::CRLF:
        printf("    LineEnding: CRLF");
        break;
    case doc_line_endings::UNKNOWN:
        printf("    LineEnding: UNKNOWN");
        break;
    }

    switch (Info.IndentStyle) {
    case doc_indent_style::SPACES:
        printf("    IndentStyle: SPACES %u", Info.IndentSize);
        break;
    case doc_indent_style::TABS:
        printf("    IndentStyle: TABS");
        break;
    case doc_indent_style::UNKNOWN:
        printf("    IndentStyle: UNKNOWN");
        break;
    }

    printf("\n");
}