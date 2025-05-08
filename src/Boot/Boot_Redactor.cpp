#include "SDL3/SDL_render.h"
#include "ui/Builder.hpp"
#include "ui/Focus.hpp"
#include "ui/Layout.hpp"
#include "redactor/editor_view.hpp"
#include <cstdlib>
#include <locale.h>
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <SDL3_image/SDL_image.h>
#include <stdlib.h>
#include "redactor/Graphics.hpp"
#include "redactor/ResourcePack.hpp"

struct app_state 
{
    SDL_Window *Window; 
    SDL_Renderer *Renderer;
    TTF_TextEngine *TextEngine;

    graphics_renderer Graphics;
    resource_loader Resources;

    focus_manager Focus;

    bool ShowSidebar;

    editor_view EditorView;
};

static void AssertSDL(bool test, const char *message)
{
    if (!test)
    {
        SDL_Log("%s: %s", message, SDL_GetError());
        exit(1);
    }
}

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
{
    setlocale(LC_ALL, "en_US.UTF-8");

    SDL_SetAppMetadata("Redactor", "1.0", "com.redactor.redactor");

    app_state *AppState = (app_state *)SDL_calloc(sizeof(app_state), 1);
    AssertSDL(AppState, "Couldn't allocate app state");

    AssertSDL(SDL_Init(SDL_INIT_VIDEO), "Couldn't initialize SDL");
    AssertSDL(SDL_CreateWindowAndRenderer("redactor", 1280, 720, SDL_WINDOW_MOUSE_FOCUS|SDL_WINDOW_RESIZABLE, &AppState->Window, &AppState->Renderer), "Couldn't create window/renderer");
    AssertSDL(TTF_Init(), "Couldn't initialize SDL_ttf");
    AppState->TextEngine = TTF_CreateRendererTextEngine(AppState->Renderer);
    AssertSDL(AppState->TextEngine, "Couldn't create text engine");
    SDL_SetRenderDrawBlendMode(AppState->Renderer, SDL_BLENDMODE_BLEND);
    SDL_StartTextInput(AppState->Window);
    SDL_SetWindowMinimumSize(AppState->Window, 400, 200);

    *appstate = AppState;
 
    AppState->Graphics = graphics_renderer::Create(AppState->Renderer, AppState->Window, AppState->TextEngine);
    AppState->Resources = resource_loader::Create();
    AppState->Resources.AddFont("font.ui", "assets/uifont.ttf", 20);
    AppState->Resources.AddFont("font.code", "assets/codefont.ttf", 20);
    AppState->Resources.AddImage("img.icons", "assets/icons.png");
    AppState->Resources.AddSubImage("img.icons.close", "img.icons", {156, 0, 78, 76});
    AppState->Resources.AddSubImage("img.icons.maximize", "img.icons", {78, 0, 78, 76});
    AppState->Resources.AddSubImage("img.icons.minimize", "img.icons", {0, 0, 78, 76});
    AppState->Resources.AddSubImage("img.icons.sidebar.on", "img.icons", {156+78, 0, 78, 76});
    AppState->Resources.AddSubImage("img.icons.sidebar.off", "img.icons", {156+78*2, 0, 78, 76});
    AppState->Resources.AddImage("img.logo", "assets/logo.png");
    AppState->Resources.Load(AppState->Renderer);
    AppState->Focus = focus_manager::Create();

    resources_t Resources = {0};
    Resources.font_mono = AppState->Resources.Pack.GetFont(str::FromCStr("font.code"));
    Resources.font_mono_big = AppState->Resources.Pack.GetFont(str::FromCStr("font.code"));
    Resources.font_ui = AppState->Resources.Pack.GetFont(str::FromCStr("font.ui"));
    config_t Config = get_default_config();

    AppState->EditorView = editor_view_init("asdf", Resources, Config);

    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event)
{
    app_state *AppState = (app_state *)appstate;

    if (event->type == SDL_EVENT_QUIT)
    {
        return SDL_APP_SUCCESS;
    }

    if (event->type == SDL_EVENT_MOUSE_MOTION)
    {
        AppState->Focus.EventMouseMove(event->motion.x, event->motion.y);
    }

    if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT)
    {
        AppState->Focus.EventClick();
    }

    editor_view_handle_event(&AppState->EditorView, event);
    
    return SDL_APP_CONTINUE;
}

void AddCommandFromLayoutResult(graphics_builder *GraphicsBuilder, layout_result_obj *Obj)
{
    rect ExpandedRect = {Obj->Rect.x, Obj->Rect.y, Obj->Rect.w, Obj->Rect.h};

    switch (Obj->Element->MediaType)
    {
    case ui_media_type::None:
        GraphicsBuilder->AddRect(Obj->Element->Color, Obj->Rect);
        GraphicsBuilder->AddRect(Obj->Element->ColorTop, {ExpandedRect.x, ExpandedRect.y, ExpandedRect.w, 1});
        GraphicsBuilder->AddRect(Obj->Element->ColorBottom, {ExpandedRect.x, ExpandedRect.y + ExpandedRect.h - 1, ExpandedRect.w, 1});
        GraphicsBuilder->AddRect(Obj->Element->ColorLeft, {ExpandedRect.x, ExpandedRect.y, 1, ExpandedRect.h});
        GraphicsBuilder->AddRect(Obj->Element->ColorRight, {ExpandedRect.x + ExpandedRect.w - 1, ExpandedRect.y, 1, ExpandedRect.h});
        break;
    case ui_media_type::Image:
        GraphicsBuilder->AddImage(Obj->Element->Resource.ToCStr(), Obj->Rect);
        break;
    case ui_media_type::Text:
        GraphicsBuilder->AddText(Obj->Element->Resource.ToCStr(), Obj->Element->Text.ToCStr(), Obj->Element->Color, {Obj->Rect.x, Obj->Rect.y});
        break;
    }
}

bool AddIconButton(ui_builder *Builder, const_cstr Resource, f32 Size, const_cstr ID)
{
    bool Pressed = false;

    Builder->BeginRow();
        Builder->SetID(ID);
        if (Builder->IsHovered())
        {
            Builder->SetColor(0x444444FF);
        }
        Pressed = Builder->IsPressed();
        Builder->SetPadding(12, 12);
        Builder->MediaImage(Resource, Size);
    Builder->End();

    return Pressed;
}

SDL_AppResult SDL_AppIterate(void *appstate)
{
    bool Quit = false;
    app_state *AppState = (app_state *)appstate;

    SDL_SetRenderDrawColorFloat(AppState->Renderer, 0, 0, 0, 1.0f);
    SDL_RenderClear(AppState->Renderer);

    int WindowWidth, WindowHeight;
    SDL_GetWindowSize(AppState->Window, &WindowWidth, &WindowHeight);

    ui_builder Builder = ui_builder::BeginRoot(&AppState->Focus, &AppState->Resources.Pack, WindowWidth, WindowHeight);
        Builder.SetPadding(1, 1);
        Builder.SetBorder(0x444444FF);
        Builder.BeginColumn();
            Builder.SetColor(0x333333FF);
            Builder.SetDims(Builder.DimProp(1.0f), Builder.DimProp(1.0f));
            Builder.BeginRow();
                Builder.SetBorder(0, 0x444444FF, 0, 0);
                Builder.SetDims(Builder.DimProp(1.0f), Builder.DimAuto());
                Builder.SetAlign(0.0f, 0.5f);
                Builder.BeginRow();
                    Builder.SetPadding(5, 5);
                    Builder.BeginRow();
                        Builder.SetPadding(10, 0);
                        Builder.SetID("logo");
                        if (Builder.IsHovered())
                        {
                            Builder.SetColor(0x444444FF);
                        }
                        Builder.SetAlign(0.0f, 0.5f);
                        Builder.BeginRow();
                            Builder.SetPadding(5, 5);
                            Builder.MediaImage("img.logo", 24);
                        Builder.End();
                        Builder.MediaText("font.ui", "Redactor", 0xEEEEEEFF);
                    Builder.End();
                Builder.End();
                Builder.Spring(1.0f);
                Builder.BeginRow();
                    Builder.SetPadding(5, 5);
                    Builder.SetDims(Builder.DimProp(2.0f), Builder.DimAuto());
                    Builder.BeginRow();
                        Builder.SetID("search");
                        if (Builder.IsHovered())
                        {
                            Builder.SetBorder(0x666666FF);
                            Builder.SetColor(0x555555FF);
                        }
                        else
                        {
                            Builder.SetBorder(0x555555FF);
                            Builder.SetColor(0x444444FF);
                        }
                        Builder.SetAlign(0.5f, 0.5f);
                        Builder.SetPadding(5, 5);
                        Builder.SetDims(Builder.DimProp(1.0f), Builder.DimAuto());
                        Builder.MediaText("font.ui", "Search...", 0xBBBBBBFF);
                    Builder.End();
                Builder.End();
                Builder.Spring(1.0f);
                const char *SidebarIcon = AppState->ShowSidebar ? "img.icons.sidebar.on" : "img.icons.sidebar.off";
                if (AddIconButton(&Builder, SidebarIcon, 21, "sidebar"))
                {
                    AppState->ShowSidebar = !AppState->ShowSidebar;
                }
                Builder.Spring(0.2f);
                if (AddIconButton(&Builder, "img.icons.minimize", 21, "minimize"))
                {
                    SDL_MinimizeWindow(AppState->Window);
                }
                if (AddIconButton(&Builder, "img.icons.maximize", 21, "maximize"))
                {
                    SDL_MaximizeWindow(AppState->Window);
                }
                if (AddIconButton(&Builder, "img.icons.close", 21, "close"))
                {
                    Quit = true;
                }
            Builder.End();
            Builder.BeginRow();
                Builder.SetColor(0x222222FF);
                Builder.SetDims(Builder.DimProp(1.0f), Builder.DimProp(1.0f));
                if (AppState->ShowSidebar)
                {
                    Builder.BeginColumn();
                        Builder.SetDims(Builder.DimPx(400), Builder.DimProp(1));
                        Builder.SetColor(0x333333FF);
                        Builder.SetBorder(0, 0, 0, 0x444444FF);
                        Builder.SetPadding(10, 10);
                    Builder.End();
                }
                Builder.BeginRow();
                    Builder.SetPadding(10, 10);
                    Builder.SetDims(Builder.DimProp(1.0f), Builder.DimProp(1.0f));
                    Builder.BeginRow();
                        Builder.SetID("editor");
                        AppState->EditorView.focused = Builder.IsFocused();
                        AppState->EditorView.hovered = Builder.IsHovered();
                        Builder.SetDims(Builder.DimProp(1.0f), Builder.DimProp(1.0f));
                        Builder.SetColor(0x222222FF);
                        Builder.SetBorder(0, 0, 0, 0x444444FF);
                    Builder.End();
                Builder.End();
            Builder.End();
        Builder.End();
    Builder.End();
    
    ui_builder_result Result = Builder.Leak();
    layout_result LayoutResult = Layout(&Result);
    
    graphics_builder GraphicsBuilder = graphics_builder::Begin();
    for (usz i = 0; i < LayoutResult.Count; i++)
    {
        layout_result_obj *Obj = &LayoutResult.Results[i];

        if (Obj->Element->Hash != 0)
        {
            AppState->Focus.AddElement(Obj->Element->Hash, Obj->Rect);
        }

        if (Obj->Element->ID.Equals(str::FromCStr("editor")))
        {
            AppState->EditorView.dest = Obj->Rect;
            editor_view_draw(&AppState->EditorView, &GraphicsBuilder);
        }
        else
        {
            AddCommandFromLayoutResult(&GraphicsBuilder, Obj);
        }
    }

    graphics_buffer *Buffer = GraphicsBuilder.End();
    for (usz i = 0; i < Buffer->Size; i++)
    {
        graphics_command *Command = &Buffer->Commands[i];
    }
    AppState->Graphics.Render(Buffer, &AppState->Resources.Pack);

    GraphicsBuilder.Free();
    Builder.Free();
    free(LayoutResult.Results);

    SDL_RenderPresent(AppState->Renderer);

    if (Quit)
    {
        return SDL_APP_SUCCESS;
    }

    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *appstate, SDL_AppResult result)
{
    app_state *AppState = (app_state *)appstate;

    SDL_DestroyRenderer(AppState->Renderer);
    SDL_DestroyWindow(AppState->Window);
}
