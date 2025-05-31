#include <functional>
#include "Basics/StrBuilder.hpp"
#include "Ext/Extension.hpp"
#include "Redactor/FS.hpp"
#include "SDL3/SDL_dialog.h"
#include "SDL3/SDL_events.h"
#include "SDL3/SDL_keycode.h"
#include "SDL3/SDL_log.h"
#include "SDL3/SDL_mutex.h"
#include "SDL3/SDL_render.h"
#include "SDL3/SDL_video.h"
#include "UI/Builder.hpp"
#include "UI/Focus.hpp"
#include "UI/Layout.hpp"
#include <cstdlib>
#include <locale.h>
#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <SDL3_image/SDL_image.h>
#include "Gfx/Graphics.hpp"
#include "Gfx/ResourcePack.hpp"
#include <assert.h>
#include "Redactor/FileTree.hpp"
#include "Doctor/Doctor.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/DocDetect.hpp"
#include <cstdio>

enum message_type
{
    None,
    OpenFile
};

struct message
{
    message_type Type;
    str Data;
};

struct message_queue
{
    static const usz MAX = 128;
    SDL_Mutex *Mux;
    strbuf StrBuf;
    message Messages[MAX];
    usz MessageCount;

    static message_queue Create()
    {
        message_queue MQ = { 0 };
        MQ.StrBuf = strbuf::Create(4096);
        return MQ;
    }

    void AddMessage(message Msg)
    {
        if (MessageCount >= MAX)
        {
            assert(false && "Message buffer overflow!");
        }

        Messages[MessageCount++] = Msg;
    }

    void Destroy()
    {
        SDL_LockMutex(Mux);
        StrBuf.Destroy();
        SDL_UnlockMutex(Mux);
    }

    void OpenFile(const char *Path)
    {
        SDL_LockMutex(Mux);
        str Data = StrBuf.AddCstr(Path);
        AddMessage({message_type::OpenFile, Data});
        SDL_UnlockMutex(Mux);
    }

    void Flush(std::function<void(message)> Callback)
    {
        SDL_LockMutex(Mux);
        for (usz I = 0; I < MessageCount; I++)
        {
            Callback(Messages[I]);
        }
        MessageCount = 0;
        StrBuf.Reset();
        SDL_UnlockMutex(Mux);
    }
};

enum class sidebar_view
{
    None,
    FileTree,
    Doctor,
    Extensions
};

struct app_state 
{
    SDL_Window *Window; 
    SDL_Renderer *Renderer;
    TTF_TextEngine *TextEngine;

    graphics_renderer Graphics;
    resource_loader Resources;

    focus_manager Focus;

    sidebar_view SidebarView;

    message_queue MQ;

    u64 TitlebarHash;

    strbuf StrBuf;
    str Filename;
    str RootDir;

    file_tree FileTree;

    extension_host ExtensionHost;

    editor Editor;

    f32 Scale;
    f32 FontScale;
};

static SDL_HitTestResult WithinHittableArea(const SDL_Point *area, int width, int height, int border_size)
{
    int dir_x = 0;
    int dir_y = 0;

    if (area->x < border_size)
    {
        dir_x = -1;
    }
    else if (area->x > width - border_size)
    {
        dir_x = 1;
    }

    if (area->y < border_size)
    {
        dir_y = -1;
    }
    else if (area->y > height - border_size)
    {
        dir_y = 1;
    }

    if (dir_x == -1 && dir_y ==  0) return SDL_HITTEST_RESIZE_LEFT;
    if (dir_x ==  1 && dir_y ==  0) return SDL_HITTEST_RESIZE_RIGHT;
    if (dir_x ==  0 && dir_y == -1) return SDL_HITTEST_RESIZE_TOP;
    if (dir_x ==  0 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOM;
    if (dir_x == -1 && dir_y == -1) return SDL_HITTEST_RESIZE_TOPLEFT;
    if (dir_x ==  1 && dir_y == -1) return SDL_HITTEST_RESIZE_TOPRIGHT;
    if (dir_x ==  1 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
    if (dir_x == -1 && dir_y ==  1) return SDL_HITTEST_RESIZE_BOTTOMLEFT;

    return SDL_HITTEST_NORMAL;
}

static SDL_HitTestResult HitTest(SDL_Window *win, const SDL_Point *area, void *data)
{
    app_state *AppState = (app_state*)data;

    SDL_HitTestResult Result = SDL_HITTEST_NORMAL;

    if (AppState->Focus.GetImmediateHoverHash({(f32)area->x, (f32)area->y}) == AppState->TitlebarHash)
    {
        Result = SDL_HITTEST_DRAGGABLE;
    }

    int WindowWidth, WindowHeight;    
    SDL_GetWindowSize(win, &WindowWidth, &WindowHeight);

    if (!(SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED))
    {
        SDL_HitTestResult _Result = WithinHittableArea(area, WindowWidth, WindowHeight, 10);
        if (_Result != SDL_HITTEST_NORMAL)
        {
            Result = _Result;
        }
    }

    return Result;
}

static void AssertSDL(bool test, const char *message)
{
    if (!test)
    {
        SDL_Log("%s: %s", message, SDL_GetError());
        exit(1);
    }
}

static void AddCommandFromLayoutResult(graphics_builder *GraphicsBuilder, layout_result_obj *Obj)
{
    rect ExpandedRect = {Obj->Rect.x, Obj->Rect.y, Obj->Rect.w, Obj->Rect.h};

    if (Obj->Element->Clip)
        GraphicsBuilder->BeginClip(Obj->Rect);

    switch (Obj->Element->MediaType) {
    case ui_media_type::None:
        GraphicsBuilder->AddRect(Obj->Element->Color, Obj->Rect);
        GraphicsBuilder->AddRect(Obj->Element->ColorTop, {ExpandedRect.x, ExpandedRect.y, ExpandedRect.w, 1});
        GraphicsBuilder->AddRect(Obj->Element->ColorBottom, {ExpandedRect.x, ExpandedRect.y + ExpandedRect.h - 1, ExpandedRect.w, 1});
        GraphicsBuilder->AddRect(Obj->Element->ColorLeft, {ExpandedRect.x, ExpandedRect.y, 1, ExpandedRect.h});
        GraphicsBuilder->AddRect(Obj->Element->ColorRight, {ExpandedRect.x + ExpandedRect.w - 1, ExpandedRect.y, 1, ExpandedRect.h});
        break;
    case ui_media_type::Image:
        GraphicsBuilder->AddImage(Obj->Element->Resource, Obj->Rect, Obj->Element->Color);
        break;
    case ui_media_type::Text:
        GraphicsBuilder->AddText(Obj->Element->Resource, Obj->Element->Text, Obj->Element->Color, Obj->Rect);
        break;
    }

    if (Obj->Element->Clip)
        GraphicsBuilder->EndClip();
}

static bool PutIconButton(ui_builder *Builder, const_cstr Resource, f32 Size, const_cstr ID)
{
    bool Pressed = false;

    Builder->BeginRow();
        Builder->SetID(ID);
        if (Builder->IsHovered())
        {
            Builder->SetColor(0x444444FF);
        }
        Pressed = Builder->IsClicked();
        Builder->SetPadding(13, 13);
        Builder->MediaImage(Resource, Size, 0xCCCCCCFF);
    Builder->End();

    return Pressed;
}

static void PutFileTree(message_queue *MQ, ui_builder *Builder, file_tree::node *Node)
{
    Builder->BeginColumn();
    Builder->SetDims(Builder->DimProp(1.0f), Builder->DimAuto());
    Builder->BeginRow();
        Builder->SetID(Node->Path.ToCStr());
        Builder->SetDims(Builder->DimProp(1.0f), Builder->DimAuto());
        Builder->SetPadding(5, 2);
        Builder->SetAlign(0.0f, 0.5f);
        if (Builder->IsHovered())
        {
            Builder->SetColor(0x444444FF);
        }
        const char *Icon = Node->IsOpen ? "img.icons.collapse" : "img.icons.expand";
        if (Node->IsDirectory)
        {
            Builder->MediaImage(Icon, 16, 0xAAAAAAFF);
        }
        Builder->BeginRow();
            Builder->SetDims(Builder->DimPx(15), Builder->DimAuto());
        Builder->End();
        if (Builder->IsClicked())
        {
            if (Node->IsDirectory)
            {
                Node->IsOpen = !Node->IsOpen;
            }
            else
            {
                MQ->OpenFile(Node->Path.ToCStr());
            }
        }
        if (Node->IsDirectory)
        {
            Builder->MediaText("font.ui", Node->Name.ToCStr(), 0xFFFFFFFF);
        }
        else
        {
            Builder->MediaText("font.ui", Node->Name.ToCStr(), 0xBBBBBBFF);
        }
    Builder->End();
    Builder->BeginColumn();
        Builder->SetDims(Builder->DimProp(1.0f), Builder->DimAuto());
        Builder->SetPadding(15, 0);
        if (Node->IsOpen)
        {
            for (file_tree::node *Child = Node->FirstChild; Child; Child = Child->NextSibling)
            {
                PutFileTree(MQ, Builder, Child);
            }
        }
    Builder->End();
    Builder->End();
}

void MaximizeOrRestore(SDL_Window *Window)
{
    if (SDL_GetWindowFlags(Window)&SDL_WINDOW_MAXIMIZED)
    {
        SDL_RestoreWindow(Window);
    }
    else
    {
        SDL_MaximizeWindow(Window);
    }
}

void PutSidebarView(app_state *AppState, ui_builder &Builder, sidebar_view View)
{
    switch (View)
    {
    case sidebar_view::FileTree:
        Builder.SetPadding(10, 10);
        if (AppState->FileTree.Root)
        {
            PutFileTree(&AppState->MQ, &Builder, AppState->FileTree.Root);
        }
        else
        {
            Builder.MediaText("font.ui", "No project is open", 0xFFFFFFFF);
        }
        break;
    case sidebar_view::Doctor:
        Doctor::log *Logs;
        usz Count;
        Builder.SetPadding(10, 10);
        Doctor::GetLogs(&Logs, &Count);
        for (usz I = 0; I < Count; I++)
        {
            rgba Color;
            switch (Logs[I].Type)
            {
            case Doctor::log::type::Error:
                Color = 0xFF9999FF;
                break;
            case Doctor::log::type::Warning:
                Color = 0xFFFFA5FF;
                break;
            case Doctor::log::type::Info:
                Color = 0xFFFFFFFF;
                break;
            }
            Builder.MediaText("font.ui", (char*)Logs[I].Message.Data, Color);
        }
        break;
    case sidebar_view::Extensions:
        if (AppState->ExtensionHost.ExtensionCount == 0)
        {
            Builder.SetPadding(10, 10);
            Builder.MediaText("font.ui", "No extensions found", 0xFFFFFFFF);
        }
        
        for (usz I = 0; I < AppState->ExtensionHost.ExtensionCount; I++)
        {
            extension *Ext = &AppState->ExtensionHost.Extensions[I];
            Builder.BeginRow();
                Builder.SetDims(Builder.DimProp(1.0f), Builder.DimAuto());
                Builder.SetPadding(10, 10);
                Builder.BeginColumn();
                    Builder.SetPadding(20, 10);
                    Builder.MediaImage("img.icons.extensions", 32, 0xFFFFFFFF);
                Builder.End();
                Builder.BeginColumn();
                    Builder.SetDims(Builder.DimProp(1.0f), Builder.DimAuto());
                    Builder.MediaText("font.ui", Ext->Name.ToCStr(), 0xFFFFFFFF);
                    Builder.Spring(1.0f);
                    Builder.MediaText("font.ui", Ext->Path.ToCStr(), 0x999999FF);
                Builder.End();
                Builder.SetBorder(0, 0x444444FF, 0, 0);
            Builder.End();
        }
        break;
    case sidebar_view::None:
        break;
    }
}

void PutSidebar(app_state *AppState, ui_builder &Builder, sidebar_view View)
{
    if (View == sidebar_view::None)
    {
        return;
    }

    Builder.BeginColumn();
        Builder.SetDims(Builder.DimPx(400), Builder.DimProp(1));
        Builder.SetColor(0x333333FF);
        Builder.SetBorder(0, 0, 0, 0x444444FF);
        Builder.BeginRow();
            Builder.SetPadding(10, 10);
            Builder.SetAlign(0.5f, 0.5f);
            Builder.SetDims(Builder.DimProp(1.0f), Builder.DimAuto());
            switch (View)
            {
            case sidebar_view::FileTree:
                Builder.MediaText("font.ui", "File Tree", 0xFFFFFFFF);
                break;
            case sidebar_view::Doctor:
                Builder.MediaText("font.ui", "Doctor", 0xFFFFFFFF);
                break;
            case sidebar_view::Extensions:
                Builder.MediaText("font.ui", "Extensions", 0xFFFFFFFF);
                break;
            case sidebar_view::None:
                break;
            }
            Builder.SetBorder(0, 0x444444FF, 0, 0);
        Builder.End();
        Builder.BeginColumn();
            Builder.SetDims(Builder.DimProp(1.0f), Builder.DimProp(1.0f));
            PutSidebarView(AppState, Builder, View);
        Builder.End();
    Builder.End();
}

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
{
    setlocale(LC_ALL, "en_US.UTF-8");

    SDL_SetHint(SDL_HINT_WINDOWS_RAW_KEYBOARD, "1");

    Doctor::Init();

    SDL_SetAppMetadata("Redactor", "1.0", "com.redactor.redactor");

    app_state *AppState = (app_state *)SDL_calloc(sizeof(app_state), 1);
    AssertSDL(AppState, "Couldn't allocate app state");

    AssertSDL(SDL_Init(SDL_INIT_VIDEO), "Couldn't initialize SDL");
    AssertSDL(SDL_CreateWindowAndRenderer("redactor", 1280, 720, SDL_WINDOW_MOUSE_FOCUS|SDL_WINDOW_RESIZABLE|SDL_WINDOW_BORDERLESS, &AppState->Window, &AppState->Renderer), "Couldn't create window/renderer");
    SDL_SetRenderVSync(AppState->Renderer, 1);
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
    AppState->Resources.AddFont("font.code", "assets/d2coding.ttf", 20);
    AppState->Resources.AddImage("img.icons", "assets/icons.png");
    AppState->Resources.AddSubImage("img.icons.close", "img.icons", {156, 0, 78, 76});
    AppState->Resources.AddSubImage("img.icons.maximize", "img.icons", {78, 0, 78, 76});
    AppState->Resources.AddSubImage("img.icons.minimize", "img.icons", {0, 0, 78, 76});
    AppState->Resources.AddSubImage("img.icons.sidebar.on", "img.icons", {156+78, 0, 78, 76});
    AppState->Resources.AddSubImage("img.icons.sidebar.off", "img.icons", {156+78*2, 0, 78, 76});
    AppState->Resources.AddSubImage("img.icons.expand", "img.icons", {156+78*3, 0, 78, 76});
    AppState->Resources.AddSubImage("img.icons.doctor", "img.icons", {156+78*3, 0, 78, 76});
    AppState->Resources.AddSubImage("img.icons.collapse", "img.icons", {0, 0, 78, 76});
    AppState->Resources.AddSubImage("img.icons.extensions", "img.icons", {156+78*4, 0, 78, 76});
    AppState->Resources.AddImage("img.logo", "assets/logo.png");
    AppState->Resources.Load(AppState->Renderer);
    AppState->Focus = focus_manager::Create();

    AppState->MQ = message_queue::Create();
    AppState->StrBuf = strbuf::Create(4096);
    AppState->Scale = 1.0;
    AppState->FontScale = 1.0;
    AppState->ExtensionHost = extension_host::Create();
    AppState->ExtensionHost.LoadDirectory("extensions"_s);
    AppState->Editor = editor::Create();

    SDL_SetWindowHitTest(AppState->Window, HitTest, AppState);

    SDL_Log("argc: %d\n", argc);

    if (argc == 2)
    {
        AppState->RootDir = AppState->StrBuf.AddCstr(argv[1]);
        AppState->FileTree = file_tree::Open(AppState->RootDir);
    }

    return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event)
{
    app_state *AppState = (app_state *)appstate;

    if (event->type == SDL_EVENT_QUIT)
    {
        return SDL_APP_SUCCESS;
    }

    if (event->type == SDL_EVENT_WINDOW_RESIZED)
    {
        AppState->Graphics.Resize();
    }

    if (event->type == SDL_EVENT_MOUSE_MOTION)
    {
        AppState->Focus.EventMouseMove(event->motion.x, event->motion.y);
    }

    if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT)
    {
        AppState->Focus.EventMouseDown();
    }

    if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.button == SDL_BUTTON_LEFT)
    {
        AppState->Focus.EventMouseUp();
    }

    if (event->type == SDL_EVENT_KEY_DOWN && event->key.key == SDLK_EQUALS && event->key.mod & SDL_KMOD_CTRL)
    {
        AppState->Scale += 0.1;
    }

    if (event->type == SDL_EVENT_KEY_DOWN && event->key.key == SDLK_MINUS && event->key.mod & SDL_KMOD_CTRL)
    {
        AppState->Scale -= 0.1;
    }

    if (event->type == SDL_EVENT_KEY_DOWN && event->key.key == SDLK_S && event->key.mod & SDL_KMOD_CTRL)
    {
        AppState->Editor.Save(AppState->Filename);
    }

    AppState->Editor.Event(*event, AppState->Resources.Pack);

    AppState->Scale = Math::Clamp(AppState->Scale, 0.25f, 10.0f);
    
    return SDL_APP_CONTINUE;
}

static void OpenFileCallback(void *Userdata, const char *const *FileList, int Filter)
{
    app_state *AppState = (app_state*)Userdata;

    for (usz I = 0; FileList[I]; I++)
    {
        AppState->MQ.OpenFile(FileList[I]);
    }
}

static void OpenFileDialog(app_state *AppState)
{
    SDL_ShowOpenFileDialog(OpenFileCallback, AppState, AppState->Window, NULL, 0, NULL, true);
}

SDL_AppResult SDL_AppIterate(void *appstate)
{
    bool Quit = false;
    app_state *AppState = (app_state *)appstate;

    AppState->MQ.Flush([&](message Msg){
        AppState->StrBuf.Reset();
        if (Msg.Type == message_type::OpenFile) {
            AppState->Filename = AppState->StrBuf.AddStr(Msg.Data);
            fs_raw_file File = FS_ReadRawFile(Msg.Data); 
            str FileStr = {File.Data, File.Size};
            AppState->Editor.Destroy();
            AppState->Editor = editor::CreateFromStr(FileStr);
            FS_FreeRawFile(&File);
        }
    });

    int WindowWidth, WindowHeight;
    SDL_GetWindowSize(AppState->Window, &WindowWidth, &WindowHeight);

    TTF_SetFontSize(AppState->Resources.Pack.GetFont(str::FromCStr("font.ui")), 20); 
    TTF_SetFontSize(AppState->Resources.Pack.GetFont(str::FromCStr("font.code")), 20); 

    AppState->Focus.Clear();

    ui_builder Builder = ui_builder::BeginRoot(&AppState->Focus, &AppState->Resources.Pack, WindowWidth/AppState->Scale, WindowHeight/AppState->Scale);
        Builder.SetPadding(1, 1);
        Builder.SetBorder(0x444444FF);
        Builder.BeginColumn();
            Builder.SetColor(0x333333FF);
            Builder.SetDims(Builder.DimProp(1.0f), Builder.DimProp(1.0f));
            Builder.BeginRow();
                Builder.SetID("titlebar");
                // HACK!!
                AppState->TitlebarHash = Builder.Current->Hash;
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
                        Builder.SetID("open");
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
                        if (Builder.IsClicked())
                        {
                            OpenFileDialog(AppState);
                        }
                        Builder.SetAlign(0.5f, 0.5f);
                        Builder.SetPadding(5, 5);
                        Builder.SetDims(Builder.DimProp(1.0f), Builder.DimAuto());
                        Builder.MediaText("font.ui", "Open...", 0xBBBBBBFF);
                    Builder.End();
                Builder.End();
                Builder.Spring(1.0f);
                const char *SidebarIcon = AppState->SidebarView != sidebar_view::None ? "img.icons.sidebar.on" : "img.icons.sidebar.off";
                if (PutIconButton(&Builder, SidebarIcon, 21, "sidebar"))
                {
                    if (AppState->SidebarView == sidebar_view::FileTree)
                    {
                        AppState->SidebarView = sidebar_view::None;
                    }
                    else
                    {
                        AppState->SidebarView = sidebar_view::FileTree;
                    }
                }
                if (PutIconButton(&Builder, "img.icons.doctor", 21, "doctor"))
                {
                    AppState->SidebarView = sidebar_view::Doctor;
                }
                if (PutIconButton(&Builder, "img.icons.extensions", 21, "extensions"))
                {
                    AppState->SidebarView = sidebar_view::Extensions;
                }
                Builder.Spring(0.2f);
                if (PutIconButton(&Builder, "img.icons.minimize", 21, "minimize"))
                {
                    SDL_MinimizeWindow(AppState->Window);
                }
                if (PutIconButton(&Builder, "img.icons.maximize", 21, "maximize"))
                {
                    MaximizeOrRestore(AppState->Window);
                }
                if (PutIconButton(&Builder, "img.icons.close", 21, "close"))
                {
                    Quit = true;
                }
            Builder.End();
            Builder.BeginRow();
                Builder.SetColor(0x222222FF);
                Builder.SetDims(Builder.DimProp(1.0f), Builder.DimProp(1.0f));
                PutSidebar(AppState, Builder, AppState->SidebarView);
                Builder.BeginColumn();
                    Builder.SetDims(Builder.DimProp(1.0f), Builder.DimProp(1.0f));
                    Builder.BeginRow();
                        Builder.SetDims(Builder.DimProp(1.0f), Builder.DimAuto());
                        Builder.SetColor(0x333333FF);
                        Builder.SetBorder(0, 0x444444FF, 0, 0);
                        Builder.SetPadding(10, 10);
                        Builder.SetAlign(0.5f, 0.5f);
                        if (AppState->Filename.Data == NULL)
                        {
                            Builder.MediaText("font.ui", "<scratch>", 0xFFFFFFFF);
                        }
                        else
                        {
                            Builder.MediaText("font.ui", (char*)AppState->Filename.Data, 0xFFFFFFFF);
                        }
                        if (AppState->Editor.IsDirty)
                        {
                            Builder.MediaText("font.ui", "(Modified)", 0xFFFFFFFF);
                        }
                    Builder.End();
                    Builder.BeginScreen();
                        Builder.SetDims(Builder.DimProp(1.0f), Builder.DimProp(1.0f));
                        Builder.BeginRow();
                            Builder.SetID("editor");
                            Builder.SetDims(Builder.DimProp(1.0f), Builder.DimProp(1.0f));
                            Builder.SetColor(0x222222FF);
                            Builder.SetBorder(0, 0, 0, 0x444444FF);
                        Builder.End();
                        Builder.BeginRow();
                            Builder.SetDims(Builder.DimProp(1.0f), Builder.DimProp(1.0f));
                            Builder.SetPadding(10, 10);
                            Builder.SetAlign(1.0f, 1.0f);
                            Builder.BeginRow();
                                Builder.SetColor(0x333333FF);
                                Builder.SetBorder(0x444444FF);
                                if (PutIconButton(&Builder, "img.icons.expand", 21, "expand"))
                                {
                                    AppState->FontScale += 0.1;
                                }
                                if (PutIconButton(&Builder, "img.icons.collapse", 21, "collapse"))
                                {
                                    AppState->FontScale -= 0.1;
                                }
                                AppState->FontScale = Math::Clamp(AppState->FontScale, 0.25f, 4.0f);
                            Builder.End();
                        Builder.End();
                    Builder.End();
                    Builder.BeginRow();
                        Builder.SetDims(Builder.DimProp(1.0f), Builder.DimAuto());
                        Builder.SetPadding(3, 3);
                        Builder.SetColor(0x333333FF);
                        Builder.SetBorder(0x444444FF, 0, 0, 0);
                        switch (AppState->Editor.DocInfo.LineEnding) {
                        case doc_line_endings::CR:
                            Builder.MediaText("font.ui", "CR", 0xCCCCCCFF);
                            break;
                        case doc_line_endings::CRLF:
                            Builder.MediaText("font.ui", "CRLF", 0xCCCCCCFF);
                            break;
                        case doc_line_endings::LF:
                            Builder.MediaText("font.ui", "LF", 0xCCCCCCFF);
                            break;
                        case doc_line_endings::UNKNOWN:
                            Builder.MediaText("font.ui", "UNK", 0xCCCCCCFF);
                            break;
                        }
                        Builder.MediaText("font.ui", "  |  ", 0xCCCCCCFF);
                        switch (AppState->Editor.DocInfo.IndentStyle) {
                        case doc_indent_style::TABS:
                            Builder.MediaText("font.ui", "TABS", 0xCCCCCCFF);
                            break;
                        case doc_indent_style::SPACES:
                            {
                                char buf[32];
                                snprintf(buf, 32, "SPACES %u", AppState->Editor.DocInfo.IndentSize);
                                Builder.MediaText("font.ui", buf, 0xCCCCCCFF);
                            }
                            break;
                        case doc_indent_style::UNKNOWN:
                            Builder.MediaText("font.ui", "UNKNOWN", 0xCCCCCCFF);
                            break;
                        }
                        Builder.MediaText("font.ui", "  |  ", 0xCCCCCCFF);
                        char buf[32];
                        snprintf(buf, 32, "line: %u | col: %u", AppState->Editor.Cursor.Line+1, AppState->Editor.Cursor.Column+1);
                        Builder.MediaText("font.ui", buf, 0xCCCCCCFF);

                        
                    Builder.End();
                Builder.End();
            Builder.End();
        Builder.End();
    Builder.End();

    TTF_SetFontSize(AppState->Resources.Pack.GetFont(str::FromCStr("font.ui")), AppState->Scale*20); 
    TTF_SetFontSize(AppState->Resources.Pack.GetFont(str::FromCStr("font.code")), AppState->Scale*20*AppState->FontScale); 
    
    ui_builder_result Result = Builder.Leak();
    layout_result LayoutResult = Layout(&Result, AppState->Scale);
    
    graphics_builder GraphicsBuilder = graphics_builder::Begin();
    for (usz i = 0; i < LayoutResult.Count; i++)
    {
        layout_result_obj *Obj = &LayoutResult.Results[i];

        if (Obj->Element->Hash != 0)
        {
            AppState->Focus.AddElement(Obj->Element->Hash, Obj->Rect);
        }
        
        AddCommandFromLayoutResult(&GraphicsBuilder, Obj);

        if (Obj->Element->ID.Equals("editor"_s))
        {
            AppState->Editor.IsHovered = AppState->Focus.IsHovered(Obj->Element->Hash);
            AppState->Editor.SetRect(Obj->Rect);
            AppState->Editor.Draw(GraphicsBuilder, AppState->Resources.Pack);
        }   
    }

    graphics_buffer *Buffer = GraphicsBuilder.End();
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

    AppState->MQ.Destroy();
    AppState->ExtensionHost.Destroy();

    SDL_DestroyRenderer(AppState->Renderer);
    SDL_DestroyWindow(AppState->Window);

    Doctor::Deinit();
}