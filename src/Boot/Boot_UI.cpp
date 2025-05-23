#include "SDL3/SDL_render.h"
#include <cstdlib>
#include <locale.h>
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <SDL3_image/SDL_image.h>
#include <stdlib.h>
#include <cstdio>
#include "Basics/Defines.hpp"
#include "Basics/StrBuf.hpp"
#include "UI/Layout.hpp"
#include "UI/Builder.hpp"
#include "TextEngine/TextLayout.hpp"

struct app_state 
{
    SDL_Window *Window; 
    SDL_Renderer *Renderer;
    TTF_Font *Font;
    TTF_TextEngine *TextEngine;
};

void DrawLabel(app_state *AppState, rect Rect, const char *Label)
{
    TTF_SetFontSize(AppState->Font, 32);
    TTF_Text *Text = TTF_CreateText(AppState->TextEngine, AppState->Font, Label, 0);
    TTF_DrawRendererText(Text, Rect.x, Rect.y);
    TTF_DestroyText(Text);
}

void DrawIdRect(app_state *AppState, rect Rect, str ID)
{
    SDL_SetRenderDrawColor(AppState->Renderer, 128, 128, 128, 255);
    SDL_RenderFillRect(AppState->Renderer, &Rect);
    SDL_SetRenderDrawColor(AppState->Renderer, 255, 255, 255, 128);
    SDL_RenderRect(AppState->Renderer, &Rect);

    TTF_SetFontSize(AppState->Font, 16);
    TTF_Text *Text = TTF_CreateText(AppState->TextEngine, AppState->Font, (char*)ID.Data, ID.Size);
    
    int TextWidth, TextHeight;
    TTF_GetTextSize(Text, &TextWidth, &TextHeight);
    f32 TextX = Rect.x + (Rect.w - TextWidth) / 2;
    f32 TextY = Rect.y + (Rect.h - TextHeight) / 2;
    TTF_DrawRendererText(Text, TextX, TextY);
    TTF_DestroyText(Text);
}

void DrawDebugRect(app_state *AppState, rect Rect)
{
    TTF_SetFontSize(AppState->Font, 16);
    SDL_SetRenderDrawColor(AppState->Renderer, 255, 0, 0, 255);
    char Dims[100];
    sprintf(Dims, "w: %g, h: %g", Rect.w, Rect.h);
    TTF_Text *Text = TTF_CreateText(AppState->TextEngine, AppState->Font, Dims, 0);
    TTF_SetTextColor(Text, 255, 255, 255, 128);
    TTF_DrawRendererText(Text, Rect.x, Rect.y);
    TTF_DestroyText(Text);
    SDL_RenderRect(AppState->Renderer, &Rect);
}

void DrawParentRect(app_state *AppState, rect ParentRect)
{
    SDL_SetRenderDrawColor(AppState->Renderer, 0, 128, 0, 255);
    rect ExpandedRect = {ParentRect.x - 2, ParentRect.y - 2, ParentRect.w + 4, ParentRect.h + 4};
    SDL_RenderRect(AppState->Renderer, &ExpandedRect);
}

void DrawDebugLayout1(app_state *AppState)
{
    const rect ParentRect = {50, 100, 900.0f, 100.0f};

    flex_dimension Dimensions[] = {
        {0.0f, 100.0f, 200.0f, LAYOUT_DIMENSION_MAX},
        {1.0f, 150.0f, LAYOUT_DIMENSION_MIN, LAYOUT_DIMENSION_MAX},
        {0.2f, 0.0f, 100.0f, LAYOUT_DIMENSION_MAX},
        {1.0f, 100.0f, LAYOUT_DIMENSION_MIN, LAYOUT_DIMENSION_MAX},
    };

    const usz Count = sizeof(Dimensions) / sizeof(Dimensions[0]);

    FitLayoutDimensions(Dimensions, Count, ParentRect.w);

    DrawLabel(AppState, {ParentRect.x, ParentRect.y-50, 100, 100}, "Flexbox Layout");
    DrawParentRect(AppState, ParentRect);
    
    f32 X = 0;
    for (usz i = 0; i < Count; i++)
    {
        rect Rect = {ParentRect.x + X, ParentRect.y, Dimensions[i].Size, ParentRect.h};
        DrawDebugRect(AppState, Rect);
        X += Dimensions[i].Size;
    }
}

vector2d SizeTextObject(app_state *AppState, const char *Text)
{
    TTF_SetFontSize(AppState->Font, 24);
    int MeasuredWidth;
    int MeasuredHeight = TTF_GetFontHeight(AppState->Font);
    TTF_MeasureString(AppState->Font, Text, 0, 0, &MeasuredWidth, 0);

    MeasuredWidth += 20;
    MeasuredHeight += 20;
    return {(f32)MeasuredWidth, (f32)MeasuredHeight};
}

void PutTextObject(app_state *AppState, const char *Object, rect Rect)
{
    TTF_SetFontSize(AppState->Font, 24);
    TTF_Text *Text = TTF_CreateText(AppState->TextEngine, AppState->Font, Object, 0);
    TTF_DrawRendererText(Text, Rect.x+10, Rect.y+10);
    TTF_DestroyText(Text);
}

void DrawDebugLayout2(app_state *AppState)
{
    const int TblW = 3;
    const int TblH = 7;

    const char *TextTable[TblW*TblH] = {
        "Mapper", "Info",     "Games supported",
        "0",      "Works!?*", "https://nesdir.github.io/mapper0.html",
        "1",      "Seems to work", "https://nesdir.github.io/mapper1.html",
        "2",      "Seems to work", "https://nesdir.github.io/mapper2.html",
        "3",      "Seems to work", "https://nesdir.github.io/mapper3.html",
        "7",      "Battletoads crashes**", "https://nesdir.github.io/mapper7.html",
        "228",    "Cheetahmen 2 crashes the emulator :?", "https://nesdir.github.io/mapper228.html",
    };

    layout_table_test Table = { 0 };
    Table.Create(TblW, TblH);
    for (int i = 0; i < TblW*TblH; i++)
    {
        Table.Put(SizeTextObject(AppState, TextTable[i]));
    }

    rect *Rects = Table.GetRects();
    DrawLabel(AppState, {50, 250, 100, 100}, "Table Layout");
    for (usz i = 0; i < TblW*TblH; i++)
    {
        Rects[i].x += 50;
        Rects[i].y += 300;
        DrawParentRect(AppState, Rects[i]);
        PutTextObject(AppState, TextTable[i], Rects[i]);
    }
    
    free(Rects);
}

void DrawDebugLayout3(app_state *AppState)
{
    int w, h;
    SDL_GetWindowSize(AppState->Window, &w, &h);

    ui_builder Builder = ui_builder::BeginRoot(nullptr, nullptr, w, h);
        Builder.BeginColumn();
            Builder.SetID("Main");
            Builder.SetDims(Builder.DimProp(1), Builder.DimProp(1));

            Builder.BeginRow();
                Builder.SetDims(Builder.DimProp(1), Builder.DimAuto());
                Builder.SetID("Titlebar");
                Builder.BeginRow();
                    Builder.SetDims(Builder.DimPx(48), Builder.DimPx(48));
                    Builder.SetID("Logo");
                Builder.End();
                Builder.BeginRow();
                    Builder.SetDims(Builder.DimProp(1), Builder.DimProp(1));
                    Builder.SetID(">>>");
                Builder.End();
                Builder.BeginRow();
                    Builder.SetDims(Builder.DimProp(2), Builder.DimProp(1));
                    Builder.SetID("Search");
                Builder.End();
                Builder.BeginRow();
                    Builder.SetDims(Builder.DimPx(48), Builder.DimProp(1));
                    Builder.SetID("Icon");
                Builder.End();
                Builder.BeginRow();
                    Builder.SetDims(Builder.DimProp(1), Builder.DimProp(1));
                    Builder.SetID("<<<");
                Builder.End();
                Builder.BeginRow();
                    Builder.SetDims(Builder.DimPx(48), Builder.DimProp(1));
                    Builder.SetID("Min.");
                Builder.End();
                Builder.BeginRow();
                    Builder.SetDims(Builder.DimPx(48), Builder.DimProp(1));
                    Builder.SetID("Max.");
                Builder.End();
                Builder.BeginRow();
                    Builder.SetDims(Builder.DimPx(48), Builder.DimProp(1));
                    Builder.SetID("Close");
                Builder.End();
            Builder.End();
            Builder.BeginRow();
                Builder.SetDims(Builder.DimProp(1), Builder.DimProp(1));
                Builder.SetID("Content");
                Builder.BeginColumn();
                    Builder.SetDims(Builder.DimProp(1), Builder.DimProp(1));
                    Builder.SetID("Sidebar");
                    for (int i = 0; i < 10; i++)
                    {
                        Builder.BeginRow();
                            Builder.SetDims(Builder.DimProp(1), Builder.DimPx(24));
                            Builder.SetID("SidebarItem");
                        Builder.End();
                    }
                Builder.End();
                Builder.BeginColumn();
                    Builder.SetDims(Builder.DimProp(1), Builder.DimProp(1));
                    Builder.SetID("Main");
                    Builder.BeginRow();
                        Builder.SetDims(Builder.DimProp(1), Builder.DimAuto());
                        Builder.SetID("Header");
                        Builder.BeginRow();
                            Builder.SetDims(Builder.DimPx(48), Builder.DimPx(48));
                            Builder.SetID("Btn1");
                        Builder.End();
                        Builder.BeginRow();
                            Builder.SetDims(Builder.DimPx(48), Builder.DimPx(48));
                            Builder.SetID("Btn2");
                        Builder.End();
                        Builder.BeginRow();
                            Builder.SetDims(Builder.DimProp(1), Builder.DimProp(1));
                            Builder.SetID(">>>");
                        Builder.End();
                        Builder.BeginRow();
                            Builder.SetDims(Builder.DimPx(300), Builder.DimProp(1));
                            Builder.SetID("Document Title");
                        Builder.End();
                        Builder.BeginRow();
                            Builder.SetDims(Builder.DimProp(1), Builder.DimProp(1));
                            Builder.SetID("<<<");
                        Builder.End();
                    Builder.End();
                    Builder.BeginRow();
                        Builder.SetDims(Builder.DimProp(1), Builder.DimProp(1));
                        Builder.SetID("Text");
                    Builder.End();
                Builder.End();
            Builder.End();
        Builder.End();
    Builder.End();
    ui_builder_result Result = Builder.Leak();
    layout_result LayoutResult = Layout(&Result, 1.0f);
    for (usz i = 0; i < LayoutResult.Count; i++)
    {
        layout_result_obj *Obj = &LayoutResult.Results[i];
        DrawIdRect(AppState, Obj->Rect, Obj->Element->ID);
    }

    Builder.Free();
}

void DrawDebugLayout4(app_state *AppState)
{
    vec<inline_object> Objects = vec<inline_object>::Create();
    srand(4);
    for (usz i = 0; i < 10; i++)
    {
        Objects.Append({(f32)(rand() % 50)+100, (f32)(rand() % 100)+30});
    }
    f32 MaxWidth = 400;
    inline_layout Layout = LineLayout(Objects, MaxWidth);
    vector2d Offset = {50, 50};
    DrawParentRect(AppState, {Offset.x, Offset.y, Layout.Size.x, Layout.Size.y});
    DrawDebugRect(AppState, {Offset.x, Offset.y, MaxWidth, Layout.Size.y});
    strbuf TempBuf = strbuf::Create(1024);
    for (usz i = 0; i < Layout.SubLines.Count(); i++)
    {
        sub_line &SubLine = *Layout.SubLines.Get(i);
        DrawParentRect(AppState, {Offset.x, Offset.y + SubLine.OffsetY, SubLine.Width, SubLine.Height});
    }
    for (usz i = 0; i < Layout.Objects.Count(); i++)
    {
        TempBuf.Reset();
        inline_object &Object = *Layout.Objects.Get(i);
        rect Rect = {Offset.x + Object.Position.x, Offset.y + Object.Position.y, Object.Size.x, Object.Size.y};
        DrawIdRect(AppState, Rect, TempBuf.AddFormat("Object [%zu] %i", i, Object.SubLine));
    }
}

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

    SDL_SetAppMetadata("Redactor:UI", "1.0", "com.redactor.redactor.ui");

    app_state *AppState = (app_state *)SDL_calloc(sizeof(app_state), 1);
    AssertSDL(AppState, "Couldn't allocate app state");

    AssertSDL(SDL_Init(SDL_INIT_VIDEO), "Couldn't initialize SDL");
    AssertSDL(SDL_CreateWindowAndRenderer("redactor", 1280, 720, SDL_WINDOW_MOUSE_FOCUS|SDL_WINDOW_RESIZABLE, &AppState->Window, &AppState->Renderer), "Couldn't create window/renderer");
    AssertSDL(TTF_Init(), "Couldn't initialize SDL_ttf");
    AppState->TextEngine = TTF_CreateRendererTextEngine(AppState->Renderer);
    AssertSDL(AppState->TextEngine, "Couldn't create text engine");
    AppState->Font = TTF_OpenFont("assets/uifont.ttf", 16);
    AssertSDL(AppState->Font, "Couldn't open font");
    SDL_SetRenderDrawBlendMode(AppState->Renderer, SDL_BLENDMODE_BLEND);
    SDL_StartTextInput(AppState->Window);
    SDL_SetWindowMinimumSize(AppState->Window, 400, 200);

    *appstate = AppState;
 
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event)
{
    app_state *AppState = (app_state *)appstate;

    if (event->type == SDL_EVENT_QUIT)
    {
        return SDL_APP_SUCCESS;
    }
    
    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppIterate(void *appstate)
{
    app_state *AppState = (app_state *)appstate;

    SDL_SetRenderDrawColorFloat(AppState->Renderer, 0, 0, 0, 1.0f);
    SDL_RenderClear(AppState->Renderer);

    // DrawDebugLayout1(AppState);
    // DrawDebugLayout2(AppState);
    // DrawDebugLayout3(AppState);
    DrawDebugLayout4(AppState);
    SDL_RenderPresent(AppState->Renderer);

    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *appstate, SDL_AppResult result)
{
    app_state *AppState = (app_state *)appstate;

    SDL_DestroyRenderer(AppState->Renderer);
    SDL_DestroyWindow(AppState->Window);
}
