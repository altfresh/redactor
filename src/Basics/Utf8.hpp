#ifndef UTF8_HPP
#define UTF8_HPP

#include "Basics/Defines.hpp"


namespace Utf8
{

static inline usz GlyphLength(const char *s_)
{
    const unsigned char *s = (const unsigned char *)s_;
    const static usz clas[32] = { 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,0,0,2,2,2,2,3,3,4,5 };
    return *s == 0 ? 0 : clas[*s>>3];
}

static inline codepoint NextCStr(const char **const s_, usz *max)
{
    const static usz clas[32] = { 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,0,0,2,2,2,2,3,3,4,5 };
    unsigned char *s = (unsigned char*)*s_;
    codepoint c = 0;
    usz cl = clas[*s>>3];
    if (cl > *max) {
        return 0;
    }
    *max -= cl;
    switch (cl) {
        case 1:
            c = *s;
            break;
        case 2:
            c = (*s&0x1f)<<6;
            c |= (*++s&0x3f);
            break;
        case 3:
            c = (*s&0xf)<<12;
            c |= (*++s&0x3f)<<6;
            c |= (*++s&0x3f);
            break;
        case 4:
            c = (*s&0x7)<<18;
            c |= (*++s&0x3f)<<12;
            c |= (*++s&0x3f)<<6;
            c |= (*++s&0x3f);
            break;
    }
    *s_ = (char*)(s+!!c); 
    return c;
}

static inline codepoint NextCStrSkip(const char ** s_)
{
    usz Out = 0;
    s_ += NextCStr(s_, &Out);
    return Out;
}

static inline usz LengthCStr(const char *s)
{
    usz len = 0;
    while (*s) {
        len += 1;
        s += GlyphLength(s);
    }
    return len;
}

static inline codepoint Next(str *s)
{
    return NextCStr((const char**)&s->Data, &s->Size);
}

static inline codepoint Get(str s)
{
    return NextCStr((const char**)&s.Data, &s.Size);
}

static inline usz Length(str s)
{
    usz len = 0;
    usz i = 0;
    while (i < s.Size)
    {
        len += 1;
        i += GlyphLength((const char*)(s.Data + i));
    }
    return len;
}

}

#endif