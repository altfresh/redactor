#ifndef REDACTOR_GRAPHICS_HPP
#define REDACTOR_GRAPHICS_HPP

#include "ResourcePack.hpp"
#include "Basics/Defines.hpp"
#include "Basics/StringBuf.hpp"
#include "ScreenCache.hpp"

struct graphics_command
{
    enum class type
    {
        None,
        Text,
        Rect,
        RectLine,
        Image,
        Clip,
        Unclip
    };
    type Type;
    rgba Color;
    rect Rect;
    str Text;
    str ResourcePath;
    i32 FontSize;
};

struct graphics_buffer
{
    stringbuf TextBuffer;
    graphics_command *Commands;
    usz Size;
    usz Capacity;
};

struct graphics_builder
{
    graphics_buffer Buffer;

    static graphics_builder Begin();
    graphics_buffer *End();
    void Free();

    void AddText(const_cstr Font, const_cstr Text, rgba Color, rect Rect);
    void AddRect(rgba Color, rect Rect);
    void AddRectLine(rgba Color, rect Rect);
    void AddImage(const_cstr ResourcePath, rect DestRect, rgba Color = 0xFFFFFFFF);
    void BeginClip(rect Rect);
    void EndClip();
};

struct graphics_renderer
{
    SDL_Renderer *Renderer;
    SDL_Window *Window;
    TTF_TextEngine *TextEngine;
    screen_cache Cache;
    SDL_Texture *Target;

    static graphics_renderer Create(SDL_Renderer *Renderer, SDL_Window *Window, TTF_TextEngine *TextEngine);
    void Resize();
    void Render(graphics_buffer *Buffer, resource_pack *Res);
};

#endif