#pragma once

#include <string>
#include <string_view>
#include "Basics/Types.hpp"

namespace Utf8
{

const static UZ CLASS[32] = { 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,0,0,2,2,2,2,3,3,4,5 };

// One rule for text that isn't UTF-8 (Latin-1 files, cut-off sequences), used
// by every helper here: a glyph is a well-formed UTF-8 sequence, and any other
// byte (a stray continuation byte, a lead byte without its continuations,
// 0xF8-0xFF) is a glyph of its own, one byte long, read as U+FFFD. The bytes
// are kept as they are; only how they're counted is decided here. Without one
// rule, a stray byte hung LengthCStr and columns mapped to the wrong bytes.

// Bytes in the glyph at the start of s (at most `max`); 0 when s is empty.
static inline UZ GlyphLengthIn(const char *s_, UZ max)
{
  const unsigned char *s = (const unsigned char *)s_;
  if (max == 0) return 0;
  UZ cl = CLASS[*s>>3];
  if (cl < 2 || cl > 4 || cl > max) return 1;
  for (UZ k = 1; k < cl; k++) {
    if ((s[k] & 0xC0) != 0x80) return 1;
  }
  return cl;
}

// The same for a NUL-terminated string: 0 at its end. A NUL is never a
// continuation byte, so this doesn't read past the end.
static inline UZ GlyphLength(const char *s_)
{
  if (*s_ == 0) return 0;
  UZ cl = CLASS[(unsigned char)*s_ >> 3];
  return GlyphLengthIn(s_, cl < 2 || cl > 4 ? 1 : cl);
}

// The code point at *s_ (U+FFFD for a byte that isn't UTF-8), moving *s_ and
// *max past it. 0 at the end (*max == 0) or at a NUL, without moving.
static inline Rune NextCStr(const char **const s_, UZ *max)
{
  const unsigned char *s = (const unsigned char *)*s_;
  if (*max == 0 || *s == 0) return 0;
  UZ n = GlyphLengthIn(*s_, *max);
  Rune c;
  switch (CLASS[*s>>3] == n ? n : 0) {
  case 1: c = *s; break;
  case 2: c = ((Rune)(s[0]&0x1f)<<6) | (s[1]&0x3f); break;
  case 3: c = ((Rune)(s[0]&0x0f)<<12) | ((Rune)(s[1]&0x3f)<<6) | (s[2]&0x3f); break;
  case 4: c = ((Rune)(s[0]&0x07)<<18) | ((Rune)(s[1]&0x3f)<<12) | ((Rune)(s[2]&0x3f)<<6) | (s[3]&0x3f); break;
  default: c = 0xFFFD; break;
  }
  *s_ += n;
  *max -= n;
  return c;
}

static inline Rune NextCStrSkip(const char ** s_)
{
  UZ Out = 0;
  s_ += NextCStr(s_, &Out);
  return Out;
}

static inline UZ LengthCStr(const char *s)
{
  UZ len = 0;
  while (*s) {
    len += 1;
    s += GlyphLength(s);
  }
  return len;
}

static inline Rune Next(std::string_view &s)
{
  const char *data = s.data();
  size_t size = s.size();

  Rune rune = NextCStr(&data, &size);

  s = {data, size};
  return rune;
}

static inline Rune Get(std::string_view s)
{
  const char *data = s.data();
  size_t size = s.size();

  return NextCStr((const char**)data, &size);
}

static inline UZ Length(std::string_view s)
{
  UZ len = 0;
  UZ i = 0;
  while (i < s.size()) {
    len += 1;
    i += GlyphLengthIn(s.data() + i, s.size() - i);  // never past the view
  }
  return len;
}

// The byte where glyph `glyphs` of s starts (s.size() past its end).
static inline UZ ByteOfGlyph(std::string_view s, UZ glyphs)
{
  UZ byte = 0;
  for (UZ g = 0; g < glyphs && byte < s.size(); g++) byte += GlyphLengthIn(s.data() + byte, s.size() - byte);
  return byte;
}

// Appends r to out as UTF-8 (1-4 bytes; no check for surrogates or > U+10FFFF).
static inline void Append(std::string &out, U32 r)
{
  if (r < 0x80) {
    out += (char)r;
  } else if (r < 0x800) {
    out += (char)(0xC0 | (r >> 6));
    out += (char)(0x80 | (r & 0x3F));
  } else if (r < 0x10000) {
    out += (char)(0xE0 | (r >> 12));
    out += (char)(0x80 | ((r >> 6) & 0x3F));
    out += (char)(0x80 | (r & 0x3F));
  } else {
    out += (char)(0xF0 | (r >> 18));
    out += (char)(0x80 | ((r >> 12) & 0x3F));
    out += (char)(0x80 | ((r >> 6) & 0x3F));
    out += (char)(0x80 | (r & 0x3F));
  }
}

}
