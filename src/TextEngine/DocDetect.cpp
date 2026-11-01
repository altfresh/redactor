#include "DocDetect.hpp"
#include "Doctor/Doctor.hpp"
#include <cassert>
#include <cstdio>

static auto TryGetCh(std::string_view doc, UZ idx) -> U8
{
  if (idx >= doc.size())
    return 0;
  return doc[idx];
}

auto IsBinaryChar(U8 ch) -> bool
{
  return (ch == 0 || ch == 0x7F || (ch < 0x09 && ch > 0) || (ch > 0x0D && ch < 0x20));
}

auto DocConvBegin(std::string_view doc, DocConvDir dir, DocLineEndings line_ending) -> DocConv
{
  DocConv It = {};
  It.dir = dir;
  It.line_ending = line_ending;
  It.doc = doc;
  return It;
}

auto DocConvNext(DocConv &conv) -> U8
{
  if (conv.idx >= conv.doc.size()) {
    return 0;
  }

  U8 ch = conv.doc[conv.idx];

  if (conv.dir == DocConvDir::WRITE) {
    if (conv.lf_latch) {
      conv.lf_latch = false;
      conv.idx++;
      conv.line++;
      conv.col = 0;
      return '\n';
    }

    if (ch == '\n' && conv.line_ending != DocLineEndings::UNKNOWN) {
      switch (conv.line_ending) {
      case DocLineEndings::CRLF:
        conv.lf_latch = true;
        return '\r';
      case DocLineEndings::UNKNOWN:
      case DocLineEndings::LF:
        conv.idx++;
        conv.line++;
        conv.col = 0;
        return '\n';
      case DocLineEndings::CR:
        conv.idx++;
        conv.line++;
        conv.col = 0;
        return '\r';
      }
    } else {
      conv.idx++;
      conv.col++;
      return ch;
    }
  } else {
    if (ch == '\r' && conv.line_ending == DocLineEndings::CRLF) {
      conv.idx++;
      conv.line++;
      conv.col = 0;
      // greedy failsafe: if LF isn't present after CR, assume there's a new line anyway
      if (conv.idx < conv.doc.size() && conv.doc[conv.idx] == '\n') {
        conv.idx++;
      }
      return '\n';
    } else if (ch == '\r' && conv.line_ending == DocLineEndings::CR) {
      conv.idx++;
      conv.line++;
      conv.col = 0;
      return '\n';
    } else if (ch == '\n' && conv.line_ending == DocLineEndings::LF) {
      conv.idx++;
      conv.line++;
      conv.col = 0;
      return '\n';
    }

    conv.idx++;
    conv.col++;
    return ch;
  }
  
  assert(false);
  
  return 0;
}

auto DocConvToStr(std::string_view doc, DocConvDir dir, DocInfo info) -> std::string
{
  std::string buf;

  buf.reserve(doc.size());
  DocConv conv = DocConvBegin(doc, dir, info.line_ending);
  // Until the end, not until a 0 comes back: a NUL byte in the text is text
  // (stopping there cut a saved file short).
  while (conv.idx < conv.doc.size()) {
    buf += (char)DocConvNext(conv);
  }

  return buf;
}

auto DocIsBinary(std::string_view head) -> bool
{
  const U8 *s = (const U8 *)head.data();
  UZ n = head.size();
  for (UZ i = 0; i < n;) {
    U8 c = s[i];
    if (c == 0) return true;
    if (c < 0x80) { i++; continue; }
    // The lead byte's length, and the range its first continuation byte may
    // take (no overlong forms, surrogates, or code points past U+10FFFF).
    UZ len = 0;
    U8 lo = 0x80, hi = 0xBF;
    if (c >= 0xC2 && c <= 0xDF) len = 2;
    else if (c == 0xE0) { len = 3; lo = 0xA0; }
    else if (c == 0xED) { len = 3; hi = 0x9F; }
    else if (c >= 0xE1 && c <= 0xEF) len = 3;
    else if (c == 0xF0) { len = 4; lo = 0x90; }
    else if (c == 0xF4) { len = 4; hi = 0x8F; }
    else if (c >= 0xF1 && c <= 0xF3) len = 4;
    else return true;
    for (UZ k = 1; k < len; k++) {
      if (i + k >= n) return false;  // cut off by the end of the head
      U8 cc = s[i + k];
      if (k == 1 ? (cc < lo || cc > hi) : (cc < 0x80 || cc > 0xBF)) return true;
    }
    i += len;
  }
  return false;
}

auto DocDetect(std::string_view doc) -> DocInfo
{
  DocInfo info = {};

  // Detect if binary
  for (UZ i = 0; i < doc.length(); i++) {
    if (IsBinaryChar(doc[i])) {
      info.type = DocType::BINARY;
      return(info);
    }
  }
  
  // Detect line endings
  for (UZ i = 0; i < doc.size(); i++) {
    if (TryGetCh(doc, i) == '\r' && TryGetCh(doc, i+1) == '\n')  {
      info.line_ending = DocLineEndings::CRLF;
      break;
    } else if (TryGetCh(doc, i) == '\r') {
      info.line_ending = DocLineEndings::CR;
      break;
    } else if (TryGetCh(doc, i) == '\n') {
      info.line_ending = DocLineEndings::LF;
      break;
    }
  }
  
  // Detect indentation style
  DocConv conv = DocConvBegin(doc, DocConvDir::READ, info.line_ending);
  U8 ch;

  bool is_line_start = true;
  // tracking deltas
  UZ space_streak1 = 0;
  UZ space_streak2 = 0;
  UZ tabs = 0;
  constexpr UZ SPACE_MAX = 32;
  UZ spaces[SPACE_MAX] = {};
  
  while ((ch = DocConvNext(conv))) {
    if (ch == '\n') {
      UZ delta = llabs((I64)space_streak1-(I64)space_streak2);
      if (delta < SPACE_MAX) {
        spaces[delta]++;
      }
      space_streak2 = space_streak1;
      space_streak1 = 0;

      is_line_start = true;
    } else if (ch != ' ' && ch != '\t') {
      is_line_start = false;
    } else if (is_line_start) {
      if (ch == '\t') {
        tabs++;
      } else if (ch == ' ') {
        space_streak1++;
      }
    }
  }

  UZ space_max = 0, space_max_idx = 0;
  for (UZ i = 1; i < SPACE_MAX; i++) {
    if (spaces[i] > space_max) {
      space_max_idx = i;
      space_max = spaces[i];
    }
  }

  if (tabs > space_max) {
    info.indent_style = DocIndentStyle::TABS;
  } else if (space_max_idx > 0) {
    info.indent_style = DocIndentStyle::SPACES;
    info.indent_size = space_max_idx;
  } else {
    Doctor::LogWarning("Ident style undetected");
    info.indent_style = DocIndentStyle::UNKNOWN;
  }

  return(info);
}

auto DocInfoPrint(DocInfo info) -> void
{
  printf("DocInfo:");
  switch (info.line_ending) {
  case DocLineEndings::CR:
    printf("    LineEnding: CR");
    break;
  case DocLineEndings::LF:
    printf("    LineEnding: LF");
    break;
  case DocLineEndings::CRLF:
    printf("    LineEnding: CRLF");
    break;
  case DocLineEndings::UNKNOWN:
    printf("    LineEnding: UNKNOWN");
    break;
  }
  
  switch (info.indent_style) {
  case DocIndentStyle::SPACES:
    printf("    IndentStyle: SPACES %u", info.indent_size);
    break;
  case DocIndentStyle::TABS:
    printf("    IndentStyle: TABS");
    break;
  case DocIndentStyle::UNKNOWN:
    printf("    IndentStyle: UNKNOWN");
    break;
  }
  
  printf("\n");
}