#include "Graphics.hpp"
#include "Basics/Defines.hpp"
#include <stdio.h>
#include <assert.h>

#define INITIAL_BUFFER_SIZE (1<<16)

static graphics_buffer MakeGraphicsBuffer()
{
    graphics_buffer Buffer = {};
    Buffer.Commands = (graphics_command *)calloc(INITIAL_BUFFER_SIZE, sizeof(graphics_command));
    Buffer.Size = 0;
    Buffer.Capacity = INITIAL_BUFFER_SIZE;
    Buffer.TextBuffer = stringbuf::Make(INITIAL_BUFFER_SIZE);
    return Buffer;
}

static void FreeGraphicsBuffer(graphics_buffer *Buffer)
{
    free(Buffer->Commands);
    Buffer->TextBuffer.Free();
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
    Builder.Buffer = MakeGraphicsBuffer();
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

void graphics_builder::AddText(const_cstr Font, const_cstr Text, rgba Color, vector2d Position)
{
    graphics_command Command = {};
    Command.Type = graphics_command::type::Text;
    Command.Color = Color;
    Command.Rect.x = Position.x;
    Command.Rect.y = Position.y;
    Command.Text = Buffer.TextBuffer.AddCstr(Text);
    Command.ResourcePath = Buffer.TextBuffer.AddCstr(Font);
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

void graphics_builder::AddImage(const_cstr ResourcePath, rect DestRect, rgba Color)
{
    graphics_command Command = {};
    Command.Type = graphics_command::type::Image;
    Command.Color = Color;
    Command.Rect = DestRect;
    Command.ResourcePath = Buffer.TextBuffer.AddCstr(ResourcePath);
    AddGraphicsCommand(&Buffer, Command);
}

graphics_renderer graphics_renderer::Create(SDL_Renderer *SDL_Renderer, SDL_Window *Window, TTF_TextEngine *TextEngine)
{
    graphics_renderer Renderer = {};
    Renderer.Renderer = SDL_Renderer;
    Renderer.Window = Window;
    Renderer.TextEngine = TextEngine;
    return Renderer;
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

void graphics_renderer::Render(graphics_buffer *Buffer, resource_pack *Res)
{
    for (usz i = 0; i < Buffer->Size; i++)
    {
        graphics_command *Command = &Buffer->Commands[i];
        u8 r = Command->Color>>24;
        u8 g = Command->Color>>16;
        u8 b = Command->Color>>8;
        u8 a = Command->Color;

        switch (Command->Type)
        {
        case graphics_command::type::None:
            break;
        case graphics_command::type::Text:
            {
                TTF_Font *Font = Res->GetFont(Command->ResourcePath);
                assert(Font != nullptr);

                TTF_Text *Text = TTF_CreateText(TextEngine, Font, (char*)Command->Text.Data, Command->Text.Size);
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

                SDL_SetTextureColorMod(Image->Texture, r, g, b);
                SDL_SetTextureAlphaMod(Image->Texture, a);

                if (Image->Trim)
                {
                    assert(SDL_RenderTexture(Renderer, Image->Texture, &Image->ClipRect, &Command->Rect));
                }
                else
                {
                    assert(SDL_RenderTexture(Renderer, Image->Texture, NULL, &Command->Rect));
                }
            }
            break;
        case graphics_command::type::Clip:
            {
                SDL_Rect ClipRect = {(int)Command->Rect.x, (int)Command->Rect.y, (int)Command->Rect.w, (int)Command->Rect.h};
                SDL_SetRenderClipRect(Renderer, &ClipRect);
            }
            break;
        case graphics_command::type::Unclip:
            {
                SDL_SetRenderClipRect(Renderer, NULL);
            }
            break;
        }
    }
}
