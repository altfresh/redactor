#ifndef RED_RED_H
#define RED_RED_H
#include "config.h"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

static inline int utf8_glyphlen(const char *s_)
{
    const unsigned char *s = (const unsigned char *)s_;
    const static int class[32] = { 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,0,0,2,2,2,2,3,3,4,5 };
    return *s == 0 ? 0 : class[*s>>3];
}

static inline int utf8_get(const char **const restrict s_, size_t *restrict max)
{
    const static size_t class[32] = { 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,0,0,2,2,2,2,3,3,4,5 };
    unsigned char *s = (unsigned char*)*s_;
    int c = 0;
    size_t cl = class[*s>>3];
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

void red_init(
    SDL_Window *window,
    SDL_Renderer *renderer,
    TTF_TextEngine *text_engine,
    TTF_Font *font_ui,
    TTF_Font *font_mono,
    struct config config,
    int argc,
    char **argv
);

void red_event(SDL_Event *event);
void red_draw();

void fs_entry_list_free(struct fs_entry_list *list);

#endif