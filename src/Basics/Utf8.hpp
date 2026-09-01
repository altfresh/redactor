#pragma once

#include <string_view>
#include "Basics/Types.hpp"

namespace Utf8
{

const static UZ CLASS[32] = { 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,0,0,2,2,2,2,3,3,4,5 };

static inline UZ GlyphLength(const char *s_)
{
  const unsigned char *s = (const unsigned char *)s_;
  return *s == 0 ? 0 : CLASS[*s>>3];
}

static inline Rune NextCStr(const char **const s_, UZ *max)
{
  unsigned char *s = (unsigned char*)*s_;
  Rune c = 0;
  UZ cl = CLASS[*s>>3];
  if (cl == 0 || cl > *max) {
    return 0;
  }
  *max -= cl;
  switch (cl) {
  case 1:
    c = *s;
    break;
  case 2:
    if (((s[1]) & 0xC0) != 0x80) { c = 0xFFFD; s += 1; break; }
    c = (*s&0x1f)<<6;
    c |= (*++s&0x3f);
    break;
  case 3:
    if (((s[1]) & 0xC0) != 0x80 || ((s[2]) & 0xC0) != 0x80) { c = 0xFFFD; s += 1; break; }
    c = (*s&0xf)<<12;
    c |= (*++s&0x3f)<<6;
    c |= (*++s&0x3f);
    break;
  case 4:
    if (((s[1]) & 0xC0) != 0x80 || ((s[2]) & 0xC0) != 0x80 || ((s[3]) & 0xC0) != 0x80) { c = 0xFFFD; s += 1; break; }
    c = (*s&0x7)<<18;
    c |= (*++s&0x3f)<<12;
    c |= (*++s&0x3f)<<6;
    c |= (*++s&0x3f);
    break;
  }
  *s_ = (char*)(s+!!c);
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
    i += GlyphLength((const char*)(s.data() + i));
  }
  return len;
}

}