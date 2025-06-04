#include "Graphics.hpp"
#include "Basics/Defines.hpp"
#include "Gfx/ResourcePack.hpp"
#include "SDL3_ttf/SDL_ttf.h"
#include <stdio.h>
#include <assert.h>
#include "Doctor/Doctor.hpp"

#define INITIAL_BUFFER_SIZE (1<<16)

static graphics_buffer CreateGraphicsBuffer()
{
    graphics_buffer Buffer = {};
    Buffer.Commands = (graphics_command *)calloc(INITIAL_BUFFER_SIZE, sizeof(graphics_command));
    Buffer.Size = 0;
    Buffer.Capacity = INITIAL_BUFFER_SIZE;
    Buffer.TextBuffer = StrBuf::Create(INITIAL_BUFFER_SIZE);
    return Buffer;
}

static void FreeGraphicsBuffer(graphics_buffer *Buffer)
{
    free(Buffer->Commands);
    Buffer->TextBuffer.Destroy();
}

static void AddGraphicsCommand(graphics_buffer *Buffer, graphics_command Command)
{
    if (Buffer->Size >= Buffer->Capacity)
    {
        Buffer->Capacity *= 2;
        Buffer->Commands = (graphics_command *)realloc(Buffer->Commands, Buffer->Capacity * sizeof(graphics_command));
    }
    Buffer->Commands[Buffer->Size++] = Command;
}

graphics_builder graphics_builder::Begin()
{
    graphics_builder Builder = {};
    Builder.Buffer = CreateGraphicsBuffer();
    return Builder;
}

graphics_buffer *graphics_builder::End()
{
    return &Buffer;
}

void graphics_builder::Free()
{
    FreeGraphicsBuffer(&Buffer);
}

void graphics_builder::AddText(Str Font, Str Text, rgba Color, rect Rect)
{
    graphics_command Command = {};
    Command.Type = graphics_command::type::Text;
    Command.Color = Color;
    Command.Rect = Rect;
    Command.Text = Buffer.TextBuffer.AddStr(Text);
    Command.ResourcePath = Buffer.TextBuffer.AddStr(Font);
    AddGraphicsCommand(&Buffer, Command);
}

void graphics_builder::AddRect(rgba Color, rect Rect)
{
    graphics_command Command = {};
    Command.Type = graphics_command::type::Rect;
    Command.Color = Color;
    Command.Rect = Rect;
    AddGraphicsCommand(&Buffer, Command);
}

void graphics_builder::AddRectLine(rgba Color, rect Rect)
{
    graphics_command Command = {};
    Command.Type = graphics_command::type::RectLine;
    Command.Color = Color;
    Command.Rect = Rect;
    AddGraphicsCommand(&Buffer, Command);
}

void graphics_builder::AddImage(Str ResourcePath, rect DestRect, rgba Color)
{
    graphics_command Command = {};
    Command.Type = graphics_command::type::Image;
    Command.Color = Color;
    Command.Rect = DestRect;
    Command.ResourcePath = Buffer.TextBuffer.AddStr(ResourcePath);
    AddGraphicsCommand(&Buffer, Command);
}

void graphics_builder::BeginClip(rect Rect)
{
    graphics_command Command = {};
    Command.Type = graphics_command::type::Clip;
    Command.Rect = Rect;
    AddGraphicsCommand(&Buffer, Command);
}

void graphics_builder::EndClip()
{
    graphics_command Command = {};
    Command.Type = graphics_command::type::Unclip;
    AddGraphicsCommand(&Buffer, Command);
}

graphics_renderer graphics_renderer::Create(SDL_Renderer *SDL_Renderer, SDL_Window *Window, TTF_TextEngine *TextEngine)
{
    graphics_renderer Renderer = {};
    Renderer.Renderer = SDL_Renderer;
    Renderer.Window = Window;
    Renderer.TextEngine = TextEngine;
    int Width, Height;
    SDL_GetWindowSize(Window, &Width, &Height);
    Renderer.Target = SDL_CreateTexture(SDL_Renderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, Width, Height);
    Renderer.Cache = screen_cache::Create((F32)Width, (F32)Height);
    return Renderer;
}

void graphics_renderer::Resize()
{
    SDL_DestroyTexture(Target);
    int Width, Height;
    SDL_GetWindowSize(Window, &Width, &Height);
    Target = SDL_CreateTexture(Renderer, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, Width, Height);
    Cache.Resize((F32)Width, (F32)Height);
}

static void _DrawRegion(graphics_renderer *Gfx, graphics_buffer *Buffer, resource_pack *Res, rect Region)
{
    SDL_Renderer *Renderer = Gfx->Renderer;
    TTF_TextEngine *TextEngine = Gfx->TextEngine;

    SDL_Rect RegionClipRect = {(int)Region.x, (int)Region.y, (int)Region.w, (int)Region.h};
    SDL_SetRenderClipRect(Renderer, &RegionClipRect);

    for (UZ i = 0; i < Buffer->Size; i++)
    {
        graphics_command *Command = &Buffer->Commands[i];
        U8 r = Command->Color>>24;
        U8 g = Command->Color>>16;
        U8 b = Command->Color>>8;
        U8 a = Command->Color;

        bool IsIntersect = !SDL_HasRectIntersectionFloat(&Command->Rect, &Region);

        if (IsIntersect && !(Command->Type == graphics_command::type::Clip || Command->Type == graphics_command::type::Unclip)) {
            continue;
        }
        
        switch (Command->Type)
        {
        case graphics_command::type::None:
            break;
        case graphics_command::type::Text:
            {
                TTF_Font *Font = Res->GetFont(Command->ResourcePath);
                assert(Font != nullptr);

                TTF_Text *Text = TTF_CreateText(TextEngine, Font, (char*)Command->Text.data, Command->Text.size);
                TTF_SetTextColor(Text, r, g, b, a);
                TTF_DrawRendererText(Text, Command->Rect.x, Command->Rect.y);
                TTF_DestroyText(Text);
            }
            break;
        case graphics_command::type::Rect:
            {
                SDL_SetRenderDrawColor(Renderer, r, g, b, a);
                SDL_RenderFillRect(Renderer, &Command->Rect);
            }
            break;
        case graphics_command::type::RectLine:
            {
                SDL_SetRenderDrawColor(Renderer, r, g, b, a);
                SDL_RenderRect(Renderer, &Command->Rect);
            }
            break;
        case graphics_command::type::Image:
            {
                resource_image *Image = Res->GetImage(Command->ResourcePath);
                assert(Image != nullptr);
                assert(Image->Texture != nullptr);

                SDL_SetTextureColorMod(Image->Texture, r, g, b);
                SDL_SetTextureAlphaMod(Image->Texture, a);

                if (Image->Trim)
                {
                    SDL_RenderTexture(Renderer, Image->Texture, &Image->ClipRect, &Command->Rect);
                }
                else
                {
                    SDL_RenderTexture(Renderer, Image->Texture, NULL, &Command->Rect);
                }
            }
            break;
        case graphics_command::type::Clip:
            {
                SDL_Rect ClipRect = {(int)Command->Rect.x, (int)Command->Rect.y, (int)Command->Rect.w, (int)Command->Rect.h};
                SDL_Rect Intersection;
                if (SDL_GetRectIntersection(&ClipRect, &RegionClipRect, &Intersection))
                {
                    SDL_SetRenderClipRect(Renderer, &Intersection);
                }
                else 
                {
                    SDL_Rect EmptyRect = {0, 0, 0, 0};
                    SDL_SetRenderClipRect(Renderer, &EmptyRect);
                }
            }
            break;
        case graphics_command::type::Unclip:
            {
                SDL_SetRenderClipRect(Renderer, &RegionClipRect);
            }
            break;
        }
    }

    SDL_SetRenderClipRect(Renderer, NULL);
}

void graphics_renderer::Render(graphics_buffer *Buffer, resource_pack *Res)
{
    for (UZ i = 0; i < Buffer->Size; i++)
    {
        graphics_command *Command = &Buffer->Commands[i];
        if (Command->Type == graphics_command::type::Text)
        {
            TTF_Font *Font = Res->GetFont(Command->ResourcePath);
            if (Font != nullptr)
            {
                int W;
                TTF_MeasureString(Font, (char*)Command->Text.data, Command->Text.size, 0, &W, NULL);
                Command->Rect.w = W+5;
                Command->Rect.h = TTF_GetFontSize(Font)+5;
            }
        }
        U64 Hash = Fnv64::HashInit();
        Hash = Fnv64::HashU64(Hash, (U64)Command->Type);
        Hash = Fnv64::HashU64(Hash, Command->Color);
        Hash = Fnv64::HashU64(Hash, Command->Rect.x);
        Hash = Fnv64::HashU64(Hash, Command->Rect.y);
        Hash = Fnv64::HashU64(Hash, Command->Rect.w);
        Hash = Fnv64::HashU64(Hash, Command->Rect.h);
        if (Command->Type == graphics_command::type::Image)
        {
            Hash = Fnv64::HashStr(Hash, Command->ResourcePath);
        }
        if (Command->Type == graphics_command::type::Text)
        {
            Hash = Fnv64::HashStr(Hash, Command->Text);
        }
        Cache.AddCommand(Hash, Command->Rect);
    }

    SDL_SetRenderTarget(Renderer, Target);
    Cache.Swap([&](U64 Hash, rect Rect){
        _DrawRegion(this, Buffer, Res, Rect);
    });
    SDL_SetRenderTarget(Renderer, NULL);
    SDL_RenderTexture(Renderer, Target, NULL, NULL);
}
