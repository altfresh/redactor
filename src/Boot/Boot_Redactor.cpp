#include <cstdio>
#include <cassert>
#include <cstdlib>
#include <clocale>
#include <variant>

#define SDL_MAIN_USE_CALLBACKS 1
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <SDL3_image/SDL_image.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_video.h>

#include "Ext/HighlightScopes.hpp"
#include "Redactor/Config.hpp"
#include "Terminal/TermColor.hpp"
#include "Ext/Extension.hpp"
#include "LSP/LspService.hpp"
#include "Basics/MsgQue.hpp"
#include "Terminal/TerminalUI.hpp"
#include "UI/Builder.hpp"
#include "UI/Focus.hpp"
#include "UI/Layout.hpp"
#include "Gfx/Graphics.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Redactor/FileTree.hpp"
#include "Doctor/Doctor.hpp"
#include "TextEngine/Editor.hpp"
#include "TextEngine/DocDetect.hpp"

enum class SidebarViewKind
{
  NONE,
  FILE_TREE,
  DOCTOR,
  AUTOCOMPLETE,
  EXTENSIONS
};

struct App
{
  SDL_Window *sdl_window;
  SDL_Renderer *sdl_renderer;
  TTF_TextEngine *sdl_textengine;

  GfxRenderer gfx;
  ResLoader res;

  FocusManager focus;

  SidebarViewKind sidebar_view;

  MsgQue open_file_que;

  U64 titlebar_hash;

  std::string *root_dir;

  FileTree *file_tree;
  ExtHost *ext_host;

  Editor *editor;

  F32 scale;
  F32 font_scale;

  LspService *lsp_service;
  TerminalUI *terminal_ui;
  Config *config;
  HighlightScopes *hl;

  bool show_term;
};

static SDL_HitTestResult WithinHittableArea(const SDL_Point *area, int width, int height, int border_size)
{
  int dir_x = 0;
  int dir_y = 0;

  if (area->x < border_size) {
    dir_x = -1;
  } else if (area->x > width - border_size) {
    dir_x = 1;
  }

  if (area->y < border_size) {
    dir_y = -1;
  } else if (area->y > height - border_size) {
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
  App *app = (App*)data;

  SDL_HitTestResult result = SDL_HITTEST_NORMAL;

  if (app->focus.GetImmediateHoverHash({(F32)area->x, (F32)area->y}) == app->titlebar_hash) {
    result = SDL_HITTEST_DRAGGABLE;
  }

  int window_w, window_h;
  SDL_GetWindowSize(win, &window_w, &window_h);

  if (!(SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED)) {
    SDL_HitTestResult _result = WithinHittableArea(area, window_w, window_h, 10);
    if (_result != SDL_HITTEST_NORMAL) {
      result = _result;
    }
  }

  return result;
}

static void AssertSDL(bool test, const char *message)
{
  if (!test) {
    SDL_Log("%s: %s", message, SDL_GetError());
    exit(1);
  }
}

static void AddCommandFromLayoutResult(GfxBuilder *gfx, LayoutResultObj *obj)
{
  Rect ExpandedRect = {obj->rect.x, obj->rect.y, obj->rect.w, obj->rect.h};

  if (obj->element->clip)
    gfx->BeginClip(obj->rect);

  switch (obj->element->media_type) {
  case UiMediaType::NONE:
    gfx->AddRect(obj->element->color, obj->rect);
    gfx->AddRect(obj->element->color_top, {ExpandedRect.x, ExpandedRect.y, ExpandedRect.w, 1});
    gfx->AddRect(obj->element->color_bottom, {ExpandedRect.x, ExpandedRect.y + ExpandedRect.h - 1, ExpandedRect.w, 1});
    gfx->AddRect(obj->element->color_left, {ExpandedRect.x, ExpandedRect.y, 1, ExpandedRect.h});
    gfx->AddRect(obj->element->color_right, {ExpandedRect.x + ExpandedRect.w - 1, ExpandedRect.y, 1, ExpandedRect.h});
    break;
  case UiMediaType::IMAGE:
    gfx->AddImage(obj->element->resource, obj->rect, obj->element->color);
    break;
  case UiMediaType::TEXT:
    gfx->AddText(obj->element->resource, obj->element->text, obj->element->color, obj->rect);
    break;
  }

  if (obj->element->clip)
    gfx->EndClip();
}

static bool PutIconButton(UiBuilder *ui, ConstCStr res_id, F32 size, ConstCStr id)
{
  bool pressed = false;

  ui->BeginRow();
    ui->SetID(id);
    if (ui->IsHovered()) {
      ui->SetColor(0x444444FF);
    }
    pressed = ui->IsClicked();
    ui->SetPadding(13, 13);
    ui->MediaImage(res_id, size, 0xCCCCCCFF);
  ui->End();

  return pressed;
}

static bool PutButton(UiBuilder *ui, ConstCStr id)
{
  bool pressed = false;

  ui->BeginRow();
    ui->SetID(id);
    ui->SetColor(0x3A3A3AFF);
    ui->SetBorder(0x444444FF);
    if (ui->IsHovered()) {
      ui->SetColor(0x444444FF);
    }
    pressed = ui->IsClicked();
    ui->SetPadding(10, 2);
    ui->MediaText("font.ui", id, 0xCCCCCCFF);
  ui->End();

  return pressed;
}

static void PutFileTree(MsgQue *mq, UiBuilder &ui, FileTree &tree, FileTree::Node &node)
{
  std::string name = node.path.filename().string();
  std::string path = node.path.string();

  ui.BeginColumn();
  ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
  ui.BeginRow();
    ui.SetID(path);
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(5, 2);
    ui.SetAlign(0.0f, 0.5f);
    if (ui.IsHovered()) {
      ui.SetColor(0x444444FF);
    }
    const char *icon = node.is_open ? "img.icons.collapse" : "img.icons.expand";
    if (node.is_directory) {
      ui.MediaImage(icon, 16, 0xAAAAAAFF);
    }
    ui.BeginRow();
      ui.SetDims(ui.DimPx(15), ui.DimAuto());
    ui.End();
    if (ui.IsClicked()) {
      if (node.is_directory) {
        node.is_open = !node.is_open;
      } else {
        mq->Send(MsgQue::PacketFromStrNonCopy(path));
      }
    }
    if (node.is_directory) {
      ui.MediaText("font.ui", name, 0xFFFFFFFF);
    } else {
      ui.MediaText("font.ui", name, 0xBBBBBBFF);
    }
  ui.End();
  ui.BeginColumn();
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(15, 0);
    if (node.is_open) {
      for (auto *child = tree.GetChild(node); child; child = tree.GetSibling(*child)) {
        PutFileTree(mq, ui, tree, *child);
      }
    }
  ui.End();
  ui.End();
}

void MaximizeOrRestore(SDL_Window *window)
{
  if (SDL_GetWindowFlags(window)&SDL_WINDOW_MAXIMIZED) {
    SDL_RestoreWindow(window);
  } else {
    SDL_MaximizeWindow(window);
  }
}

void PutSidebarView(App *app, UiBuilder &ui, SidebarViewKind view)
{
  LspClient *lsp_client;
  switch (view) {
  case SidebarViewKind::FILE_TREE:
    ui.SetPadding(10, 10);
    if (app->file_tree) {
      PutFileTree(&app->open_file_que, ui, *app->file_tree, *app->file_tree->GetRoot());
    } else {
      ui.MediaText("font.ui", "No project is open", 0xFFFFFFFF);
    }
    break;
  case SidebarViewKind::DOCTOR:
    ui.SetPadding(10, 10);
    lsp_client = app->editor->GetLSP();
    // print lsp diagnostics
    if (!lsp_client || lsp_client->diagnostics.empty()) {
      ui.MediaText("font.ui", "No diagnostics available", 0xFFFFFFFF);
    } else {
      for (const auto & diag : lsp_client->diagnostics) {
        char diagnostic[1024];
        snprintf(diagnostic, sizeof(diagnostic), "(%zu-%zu): %s",
        diag.line_start + 1, diag.line_end + 1, diag.msg.c_str());
        ui.MediaText("font.ui", diagnostic, 0xFFFFFFFF);
      }
    }
    break;
  case SidebarViewKind::AUTOCOMPLETE:
    ui.SetPadding(10, 10);
    lsp_client = app->editor->GetLSP();
    // print lsp completions
    if (!lsp_client || lsp_client->completions.empty()) {
      ui.MediaText("font.ui", "No completions available", 0xFFFFFFFF);
    } else {
      for (const auto & comp : lsp_client->completions) {
        ui.MediaText("font.ui", comp.label, 0xFFFFFFFF);
      }
    }
    break;
  case SidebarViewKind::EXTENSIONS:
    if (app->ext_host->extensions.size() == 0) {
      ui.SetPadding(10, 10);
      ui.MediaText("font.ui", "No extensions found", 0xFFFFFFFF);
    }

    for (Ext &ext : app->ext_host->extensions) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetPadding(10, 10);
        ui.BeginColumn();
          ui.SetPadding(20, 10);
          ui.MediaImage("img.icons.extensions", 32, 0xFFFFFFFF);
        ui.End();
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
          ui.MediaText("font.ui", ext.name, 0xFFFFFFFF);
          ui.Spring(1.0f);
          ui.MediaText("font.ui", ext.path, 0x999999FF);
        ui.End();
        ui.SetBorder(0, 0x444444FF, 0, 0);
      ui.End();
    }
    break;
  case SidebarViewKind::NONE:
    break;
  }
}

void PutSidebar(App *app, UiBuilder &Builder, SidebarViewKind View)
{
  if (View == SidebarViewKind::NONE) {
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
      switch (View) {
      case SidebarViewKind::FILE_TREE:
        Builder.MediaText("font.ui", "File Tree", 0xFFFFFFFF);
        break;
      case SidebarViewKind::DOCTOR:
        Builder.MediaText("font.ui", "Doctor", 0xFFFFFFFF);
        break;
      case SidebarViewKind::AUTOCOMPLETE:
        Builder.MediaText("font.ui", "Autocomplete", 0xFFFFFFFF);
        break;
      case SidebarViewKind::EXTENSIONS:
        Builder.MediaText("font.ui", "Extensions", 0xFFFFFFFF);
        break;
      case SidebarViewKind::NONE:
        break;
      }
      Builder.SetBorder(0, 0x444444FF, 0, 0);
    Builder.End();
    Builder.BeginColumn();
      Builder.SetDims(Builder.DimProp(1.0f), Builder.DimProp(1.0f));
      PutSidebarView(app, Builder, View);
    Builder.End();
  Builder.End();
}

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
{
  setlocale(LC_ALL, "en_US.UTF-8");

  SDL_SetHint(SDL_HINT_WINDOWS_RAW_KEYBOARD, "1");

  Doctor::Init();

  SDL_SetAppMetadata("Redactor", "1.0", "com.redactor.redactor");

  App *app = (App *)SDL_calloc(sizeof(App), 1);
  AssertSDL(app, "Couldn't allocate app state");

  AssertSDL(SDL_Init(SDL_INIT_VIDEO), "Couldn't initialize SDL");
  AssertSDL(SDL_CreateWindowAndRenderer("redactor", 1280, 720, SDL_WINDOW_MOUSE_FOCUS|SDL_WINDOW_RESIZABLE|SDL_WINDOW_BORDERLESS, &app->sdl_window, &app->sdl_renderer), "Couldn't create window/renderer");
  SDL_SetRenderVSync(app->sdl_renderer, 1);
  AssertSDL(TTF_Init(), "Couldn't initialize SDL_ttf");
  app->sdl_textengine = TTF_CreateRendererTextEngine(app->sdl_renderer);
  AssertSDL(app->sdl_textengine, "Couldn't create text engine");
  SDL_SetRenderDrawBlendMode(app->sdl_renderer, SDL_BLENDMODE_BLEND);
  SDL_StartTextInput(app->sdl_window);
  SDL_SetWindowMinimumSize(app->sdl_window, 400, 200);

  *appstate = app;

  auto config_result = Config::Load("redactor.toml");
  if (std::holds_alternative<Config::Error>(config_result)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Error loading config", std::get<Config::Error>(config_result).c_str(), NULL);
    exit(1);
  }

  app->config = new Config(std::get<Config>(config_result));

  app->gfx = GfxRenderer::Create(app->sdl_renderer, app->sdl_window, app->sdl_textengine);
  app->res = ResLoader::Create();
  app->res.AddFont("font.ui", app->config->font_ui, 20);
  app->res.AddFont("font.code", app->config->font_code, 20);
  app->res.AddImage("img.icons", "assets/icons.png");
  app->res.AddSubImage("img.icons.close", "img.icons", {156, 0, 78, 76});
  app->res.AddSubImage("img.icons.maximize", "img.icons", {78, 0, 78, 76});
  app->res.AddSubImage("img.icons.minimize", "img.icons", {0, 0, 78, 76});
  app->res.AddSubImage("img.icons.sidebar.on", "img.icons", {156+78, 0, 78, 76});
  app->res.AddSubImage("img.icons.sidebar.off", "img.icons", {156+78*2, 0, 78, 76});
  app->res.AddSubImage("img.icons.expand", "img.icons", {156+78*3, 0, 78, 76});
  app->res.AddSubImage("img.icons.doctor", "img.icons", {156+78*3, 0, 78, 76});
  app->res.AddSubImage("img.icons.autocomplete", "img.icons", {156+78*3, 0, 78, 76});
  app->res.AddSubImage("img.icons.collapse", "img.icons", {0, 0, 78, 76});
  app->res.AddSubImage("img.icons.extensions", "img.icons", {156+78*4, 0, 78, 76});
  app->res.AddSubImage("img.icons.term", "img.icons", {156+78*5, 0, 78, 76});
  app->res.AddImage("img.logo", "assets/logo.png");
  app->res.Load(app->sdl_renderer);
  app->focus = FocusManager::Create();

  app->open_file_que = MsgQue::New();
  app->scale = app->config->ui_scale;
  app->font_scale = 1.0;
  app->ext_host = new ExtHost();
  app->ext_host->LoadDirectory("extensions");
  #ifdef _WIN32
  app->lsp_service = new LspService({
    {"clangd",
      {{".c", "c"}, {".cpp", "cpp"}, {".h", "cpp"}, {".hpp", "cpp"}, {".cxx", "cpp"}, {".cc", "cpp"}},
      {"clangd"}},
    {"vtsls", 
      {{".ts", "typescript"}, {".tsx", "typescriptreact"}, {".js", "javascript"}, {".jsx", "javascriptreact"}},
      {"cmd", "/C", "vtsls", "--stdio"}},
  });
  #else 
  app->lsp_service = new LspService({
    {"clangd",
      {{".c", "c"}, {".cpp", "cpp"}, {".h", "cpp"}, {".hpp", "cpp"}, {".cxx", "cpp"}, {".cc", "cpp"}},
      {"clangd"}},
    {"vtsls", 
      {{".ts", "typescript"}, {"tsx", "typescriptreact"}, {"js", "javascript"}, {"jsx", "javascriptreact"}},
      {"vtsls", "--stdio"}},
  });
  #endif

  auto term_colorscheme_result = app->config->GetTermColorscheme();
  if (std::holds_alternative<Config::Error>(term_colorscheme_result)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Error loading colorscheme for terminal", std::get<Config::Error>(term_colorscheme_result).c_str(), NULL);
    exit(1);
  }

  app->hl = new HighlightScopes(app->config->GetHighlightScopes());
  app->editor = new Editor(*app->lsp_service, *app->hl);
  app->terminal_ui = new TerminalUI(app->config->terminal_cmd, std::get<TermColorscheme>(term_colorscheme_result));

  SDL_SetWindowHitTest(app->sdl_window, HitTest, app);

  Doctor::LogInfo("argc: %d", argc);

  if (argc == 2) {
    app->root_dir = new std::string(argv[1]);
    Doctor::LogInfo("Root dir: %s\n", app->root_dir->c_str());
    app->file_tree = new FileTree(*app->root_dir);
  }

  return SDL_APP_CONTINUE;
}

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *event)
{
  App *app = (App *)appstate;

  if (event->type == SDL_EVENT_QUIT) {
    return SDL_APP_SUCCESS;
  }

  if (event->type == SDL_EVENT_WINDOW_RESIZED) {
    app->gfx.Resize();
  }

  if (event->type == SDL_EVENT_MOUSE_MOTION) {
    app->focus.EventMouseMove(event->motion.x, event->motion.y);
  }

  if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.button == SDL_BUTTON_LEFT) {
    app->focus.EventMouseDown();
  }

  if (event->type == SDL_EVENT_MOUSE_BUTTON_UP && event->button.button == SDL_BUTTON_LEFT) {
    app->focus.EventMouseUp();
  }

  if (event->type == SDL_EVENT_KEY_DOWN && event->key.key == SDLK_EQUALS && event->key.mod & SDL_KMOD_CTRL) {
    app->scale += 0.1;
  }

  if (event->type == SDL_EVENT_KEY_DOWN && event->key.key == SDLK_MINUS && event->key.mod & SDL_KMOD_CTRL) {
    app->scale -= 0.1;
  }

  if (event->type == SDL_EVENT_KEY_DOWN && event->key.key == SDLK_S && event->key.mod & SDL_KMOD_CTRL) {
    if (!app->editor->Save()) {
      /* TODO: Handle if file saving didn't work */ 
    }
  }

  if (app->show_term) {
    if (!app->terminal_ui->Event(*event))
      app->editor->Event(*event, app->res.pack);
  } else {
    app->editor->Event(*event, app->res.pack);
  }


  app->scale = Math::Clamp(app->scale, 0.25f, 10.0f);

  return SDL_APP_CONTINUE;
}

static void OpenFileCallback(void *userdata, const char *const *filelist, int filter)
{
  App *app = (App*)userdata;

  for (UZ i = 0; filelist[i]; i++) {
    app->open_file_que.Send(MsgQue::PacketFromStrNonCopy(filelist[i]));
  }
}

static void OpenFileDialog(App *app)
{
  SDL_ShowOpenFileDialog(OpenFileCallback, app, app->sdl_window, NULL, 0, NULL, true);
}

static void FlushOpenFileQueue(App *app)
{
  MsgQuePacket packet;
  while (app->open_file_que.Peek(packet)) {
    delete app->editor;
    app->editor = new Editor(*app->lsp_service, *app->hl, MsgQue::PacketToStr(packet));
    MsgQue::PacketDel(packet);
  }
}

SDL_AppResult SDL_AppIterate(void *appstate)
{
  bool quit = false;
  App *app = (App *)appstate;

  FlushOpenFileQueue(app);
  app->lsp_service->Update();

  int window_w, window_h;
  SDL_GetWindowSize(app->sdl_window, &window_w, &window_h);

  TTF_SetFontSize(app->res.pack.GetFont("font.ui"), 20);
  TTF_SetFontSize(app->res.pack.GetFont("font.code"), 20);

  app->focus.Clear();

  UiBuilder ui = UiBuilder::BeginRoot(&app->focus, &app->res.pack, window_w/app->scale, window_h/app->scale);
    ui.SetPadding(1, 1);
    ui.SetBorder(0x444444FF);
    ui.BeginColumn();
      ui.SetColor(0x333333FF);
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      ui.BeginRow();
        ui.SetID("titlebar");
        // HACK!!
        app->titlebar_hash = ui.current->hash;
        ui.SetBorder(0, 0x444444FF, 0, 0);
        ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
        ui.SetAlign(0.0f, 0.5f);
        ui.BeginRow();
          ui.SetPadding(5, 5);
          ui.BeginRow();
            ui.SetPadding(10, 0);
            ui.SetID("logo");
            if (ui.IsHovered()) {
              ui.SetColor(0x444444FF);
            }
            ui.SetAlign(0.0f, 0.5f);
            ui.BeginRow();
              ui.SetPadding(5, 5);
              ui.MediaImage("img.logo", 24);
            ui.End();
            ui.MediaText("font.ui", "Redactor", 0xEEEEEEFF);
          ui.End();
        ui.End();
        ui.Spring(1.0f);
        ui.BeginRow();
          ui.SetPadding(5, 5);
          ui.SetDims(ui.DimProp(2.0f), ui.DimAuto());
          ui.BeginRow();
            ui.SetID("open");
            if (ui.IsHovered()) {
              ui.SetBorder(0x666666FF);
              ui.SetColor(0x555555FF);
            }
            else {
              ui.SetBorder(0x555555FF);
              ui.SetColor(0x444444FF);
            }
            if (ui.IsClicked()) {
              OpenFileDialog(app);
            }
            ui.SetAlign(0.5f, 0.5f);
            ui.SetPadding(5, 5);
            ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
            ui.MediaText("font.ui", "Open...", 0xBBBBBBFF);
          ui.End();
        ui.End();
        ui.Spring(1.0f);
        const char *SidebarIcon = app->sidebar_view != SidebarViewKind::NONE ? "img.icons.sidebar.on" : "img.icons.sidebar.off";
        auto sidebar_toggle = [&](SidebarViewKind which){
          if (app->sidebar_view == which) {
            app->sidebar_view = SidebarViewKind::NONE;
          } else {
            app->sidebar_view = which;
          }
        };
        if (PutIconButton(&ui, SidebarIcon, 21, "sidebar")) {
          sidebar_toggle(SidebarViewKind::FILE_TREE);
        }
        if (PutIconButton(&ui, "img.icons.doctor", 21, "doctor")) {
          sidebar_toggle(SidebarViewKind::DOCTOR);
        }
        if (PutIconButton(&ui, "img.icons.autocomplete", 21, "autocomplete")) {
          sidebar_toggle(SidebarViewKind::AUTOCOMPLETE);
        }
        if (PutIconButton(&ui, "img.icons.extensions", 21, "extensions")) {
          sidebar_toggle(SidebarViewKind::EXTENSIONS);
        }
        if (PutIconButton(&ui, "img.icons.term", 21, "termbtn")) {
          app->show_term = !app->show_term;
        }
        ui.Spring(0.2f);
        if (PutIconButton(&ui, "img.icons.minimize", 21, "minimize")) {
          SDL_MinimizeWindow(app->sdl_window);
        }
        if (PutIconButton(&ui, "img.icons.maximize", 21, "maximize")) {
          MaximizeOrRestore(app->sdl_window);
        }
        if (PutIconButton(&ui, "img.icons.close", 21, "close")) {
          quit = true;
        }
      ui.End();
      ui.BeginRow();
        ui.SetColor(0x222222FF);
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        PutSidebar(app, ui, app->sidebar_view);
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          ui.BeginRow();
            ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
            ui.SetColor(0x333333FF);
            ui.SetBorder(0, 0x444444FF, 0, 0);
            ui.SetPadding(10, 10);
            ui.SetAlign(0.5f, 0.5f);

            ui.BeginRow();
              ui.SetDims(ui.DimProp(0.5f), ui.DimAuto());
              if (app->editor->is_table) {
                if (PutButton(&ui, "Table View")) {
                  app->editor->ToggleTableView(app->res.pack);
                }
              }

              ui.Spring(1);

              if (!app->editor->file_target.is_file) {
                ui.MediaText("font.ui", "<scratch>", 0xFFFFFFFF);
              } else {
                ui.MediaText("font.ui", app->editor->file_target.filename, 0xFFFFFFFF);
              }
              
              ui.Spring(1);
              
              if (app->editor->is_dirty) {
                ui.MediaText("font.ui", "(Modified)", 0xFFFFFFFF);
              }
            ui.End();
          ui.End();
          ui.BeginScreen();
            ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
            ui.BeginRow();
              ui.SetID("editor");
              ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
              ui.SetColor(app->hl->GetOr(app->hl->Map("editor.background"), {0x222222FF}).color);
              ui.SetBorder(0, 0, 0, 0x444444FF);
            ui.End();
            ui.BeginRow();
              ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
              ui.SetPadding(10, 10);
              ui.SetAlign(1.0f, 1.0f);
              ui.BeginRow();
                ui.SetColor(0x333333FF);
                ui.SetBorder(0x444444FF);
                if (PutIconButton(&ui, "img.icons.expand", 21, "expand")) {
                  app->font_scale += 0.1;
                }
                if (PutIconButton(&ui, "img.icons.collapse", 21, "collapse")) {
                  app->font_scale -= 0.1;
                }
                app->font_scale = Math::Clamp(app->font_scale, 0.25f, 4.0f);
              ui.End();
            ui.End();
          ui.End();
          if (app->show_term) {
            ui.BeginRow();
              ui.SetID("term");
              ui.SetBorder(0x444444FF, 0, 0, 0);
              ui.SetDims(ui.DimProp(1.0f), ui.DimPx(300));
            ui.End();
          }
          ui.BeginRow();
            ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
            ui.SetPadding(3, 3);
            ui.SetColor(0x333333FF);
            ui.SetBorder(0x444444FF, 0, 0, 0);
            switch (app->editor->doc_info.line_ending) {
            case DocLineEndings::CR:
              ui.MediaText("font.ui", "CR", 0xCCCCCCFF);
              break;
            case DocLineEndings::CRLF:
              ui.MediaText("font.ui", "CRLF", 0xCCCCCCFF);
              break;
            case DocLineEndings::LF:
              ui.MediaText("font.ui", "LF", 0xCCCCCCFF);
              break;
            case DocLineEndings::UNKNOWN:
              ui.MediaText("font.ui", "UNK", 0xCCCCCCFF);
              break;
            }
            ui.MediaText("font.ui", "  |  ", 0xCCCCCCFF);
            switch (app->editor->doc_info.indent_style) {
            case DocIndentStyle::TABS:
              ui.MediaText("font.ui", "TABS", 0xCCCCCCFF);
              break;
            case DocIndentStyle::SPACES:
              {
                char buf[32];
                snprintf(buf, 32, "SPACES %u", app->editor->doc_info.indent_size);
                ui.MediaText("font.ui", buf, 0xCCCCCCFF);
              }
              break;
            case DocIndentStyle::UNKNOWN:
              ui.MediaText("font.ui", "UNKNOWN", 0xCCCCCCFF);
              break;
            }
            ui.MediaText("font.ui", "  |  ", 0xCCCCCCFF);
            char buf[32];
            snprintf(buf, 32, "line: %u | col: %u", app->editor->cursor.line+1, app->editor->cursor.column+1);
            ui.MediaText("font.ui", buf, 0xCCCCCCFF);
          ui.End();
        ui.End();
      ui.End();
    ui.End();
  ui.End();

  TTF_SetFontSize(app->res.pack.GetFont("font.ui"), app->scale*20);
  TTF_SetFontSize(app->res.pack.GetFont("font.code"), app->scale*20*app->font_scale);

  UiBuilderResult ui_result = ui.Leak();
  LayoutResult layout_result = Layout(&ui_result, app->scale);

  GfxBuilder gfx = GfxBuilder::Begin();
  for (UZ i = 0; i < layout_result.count; i++) {
    LayoutResultObj *obj = &layout_result.results[i];

    if (obj->element->hash != 0) {
      app->focus.AddElement(obj->element->hash, obj->rect);
    }

    AddCommandFromLayoutResult(&gfx, obj);

    if (obj->element->id == "editor") {
      app->editor->is_hovered = app->focus.IsHovered(obj->element->hash);
      app->editor->SetRect(obj->rect);
      app->editor->Draw(gfx, app->res.pack);
    }

    if (app->show_term && obj->element->id == "term") {
      app->terminal_ui->is_focused = app->focus.IsFocused(obj->element->hash);
      app->terminal_ui->SetViewport(obj->rect, app->res.pack);
      app->terminal_ui->Draw(app->res.pack, gfx);
    }
  }

  GfxBuffer *gfx_buffer = gfx.End();
  app->gfx.Render(gfx_buffer, &app->res.pack);
  gfx.Free();
  ui.Free();
  free(layout_result.results);

  SDL_RenderPresent(app->sdl_renderer);

  if (quit) {
    return SDL_APP_SUCCESS;
  }

  return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *appstate, SDL_AppResult result)
{
  App *app = (App *)appstate;

  app->open_file_que.Del();
  delete app->ext_host;
  delete app->lsp_service;
  delete app->file_tree;
  delete app->root_dir;

  SDL_DestroyRenderer(app->sdl_renderer);
  SDL_DestroyWindow(app->sdl_window);

  Doctor::Deinit();
}
