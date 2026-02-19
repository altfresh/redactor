#include "Redactor.hpp"
#include "Basics/TempStringBuf.hpp"
#include "Redactor/ActionMenu.hpp"
#include "Redactor/ContextMenu.hpp"
#include "Redactor/Popup.hpp"
#include "Redactor/StatusBar.hpp"
#include "Redactor/TabView.hpp"
#include "SDL3/SDL_dialog.h"
#include "SDL3/SDL_init.h"
#include "Doctor/Doctor.hpp"
#include "Basics/FS.hpp"
#include "UI/Builder.hpp"
#include "UI/Layout.hpp"
#include "Button.hpp"
#include <string_view>

struct SaveFileContext
{
  I64 tab_id;
  CmdBuf &cmd_buf;
};

static void OpenFile(Redactor &redactor, std::string_view file)
{
  redactor.open_file_que.Send({(U8*)file.data(), file.size()});
}

static void OpenFileCallback(void *userdata, const char *const *filelist, int filter)
{
  Redactor *redactor = (Redactor*)userdata;

  for (UZ i = 0; filelist[i]; i++) {
    OpenFile(*redactor, filelist[i]);
  }
}

static void SaveFileCallback(void *userdata, const char *const *filelist, int filter)
{
  SaveFileContext *ctx = (SaveFileContext*)userdata;

  if (!filelist[0]) {
    delete ctx;
    return;
  }

  const char *fname = filelist[0];
  ctx->cmd_buf.PutCmd("editor:save");
  ctx->cmd_buf.PutInt(ctx->tab_id);
  ctx->cmd_buf.PutStr(fname);
  delete ctx;
}

static void OpenEmptyFile(Redactor &redactor)
{
  redactor.open_file_que.Send({});
}

static void OpenFileDialog(Redactor &redactor)
{
  SDL_ShowOpenFileDialog(OpenFileCallback, &redactor, redactor.sdl_window, NULL, 0, NULL, true);
}

static void SaveFileDialog(Redactor &redactor)
{
  auto ctx = new SaveFileContext{redactor.editor_controller.GetTabId(), redactor.cmd_buf};

  SDL_ShowSaveFileDialog(SaveFileCallback, ctx, redactor.sdl_window, NULL, 0, NULL);
}

static void SaveFile(Redactor &redactor)
{
  if (redactor.GetEditor()) {
    if (!redactor.GetEditor()->Save()) {
      SaveFileDialog(redactor);
    }
  }
}

static void OpenFolderDialog(Redactor &redactor)
{
  SDL_ShowOpenFolderDialog(OpenFileCallback, &redactor, redactor.sdl_window, NULL, false);
}

static void CloseTab(Redactor &redactor, IZ i)
{
  if (redactor.editor_controller.IsDirty(i)) {
    redactor.unsaved_changes = true;
    redactor.unsaved_file_index = i;
  } else {
    redactor.editor_controller.CloseTab(i);
  }
}

static void TryOpenFile(Redactor &redactor, std::string_view path)
{
  try {
    if (path == "") {
      redactor.editor_controller.OpenPath(*redactor.lsp_service, redactor.hl);
    } else {
      redactor.editor_controller.OpenPath(*redactor.lsp_service, redactor.hl, path);
    }

  } catch (const std::exception &e) {
    redactor.error_view.Error("Error opening a file", e.what());
  }
}

static void FlushOpenFileQueue(Redactor &redactor)
{
  MsgQue::Packet packet;
  while (redactor.open_file_que.Peek(packet)) {
    std::string_view path = {(char*)packet.data(), packet.size()};

    if (path == "") {
      TryOpenFile(redactor, path);
    } else if (FS::IsDir(path)) {
      redactor.file_tree = FileTree(path);
      redactor.show_sidebar = true;
      redactor.sidebar_view = SidebarViewKind::FILE_TREE;
    } else {
      TryOpenFile(redactor, path);
    }
  }
}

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
  Redactor *redactor = (Redactor*)data;

  SDL_HitTestResult result = SDL_HITTEST_NORMAL;

  if (redactor->focus.GetImmediateHoverHash({(F32)area->x, (F32)area->y}) == redactor->titlebar_hash) {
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
  Rect rect = obj->rect;

  if (obj->clipped) {
    gfx->BeginClip(obj->clip_rect);
  }

  switch (obj->element->media_type) {
  case UiMediaType::NONE:
    gfx->AddRect(obj->element->color,        obj->rect);
    gfx->AddRect(obj->element->color_top,    {rect.x, rect.y, rect.w, 1});
    gfx->AddRect(obj->element->color_bottom, {rect.x, rect.y + rect.h - 1, rect.w, 1});
    gfx->AddRect(obj->element->color_left,   {rect.x, rect.y, 1, rect.h});
    gfx->AddRect(obj->element->color_right,  {rect.x + rect.w - 1, rect.y, 1, rect.h});
    break;
  case UiMediaType::IMAGE:
    gfx->AddImage(obj->element->resource, obj->rect, obj->element->color);
    break;
  case UiMediaType::TEXT:
    gfx->AddText(obj->element->resource, obj->element->text, obj->element->color, obj->rect);
    break;
  }

  if (obj->clipped) {
    gfx->EndClip();
  }
}

static bool PutIconButton(UiBuilder &ui, ConstCStr res_id, F32 size, ConstCStr id, bool selected=false)
{
  bool pressed = false;

  ui.BeginRow();
    ui.SetID(id);
    if (ui.IsHovered() || selected) {
      ui.SetColor(0x444444FF);
    }
    pressed = ui.IsClicked();
    ui.SetPadding(10, 10);
    ui.MediaImage(res_id, size, 0xCCCCCCFF);
  ui.End();

  return pressed;
}

static void PutFileTree(MsgQue &mq, UiBuilder &ui, FileTree &tree, FileTree::Node &node)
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
        mq.Send({(U8*)path.data(), path.size()});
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

void PutSidebarView(Redactor &redactor, UiBuilder &ui, SidebarViewKind view)
{
  LspClient *lsp_client;
  switch (view) {
  case SidebarViewKind::FILE_TREE:
    ui.SetPadding(10, 10);
    if (redactor.file_tree.has_value()) {
      ui.BeginColumn();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetID("FileTree");
        ui.SetOverflow(UiOverflow::CLIP, UiOverflow::SCROLL);
        PutFileTree(redactor.open_file_que, ui, *redactor.file_tree, *redactor.file_tree->GetRoot());
      ui.End();
    } else {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1), ui.DimAuto());
        ui.MediaText("font.ui", "No project is open", 0xFFFFFFFF);
        ui.Spring(1);
        if (Button(ui, "Open something")) {
          OpenFolderDialog(redactor);
        }
      ui.End();
    }
    break;
  case SidebarViewKind::DOCTOR:
    ui.SetPadding(10, 10);
    lsp_client = redactor.GetEditor()->GetLSP();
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
  case SidebarViewKind::EXTENSIONS:
    if (redactor.ext_host.extensions.size() == 0) {
      ui.SetPadding(10, 10);
      ui.MediaText("font.ui", "No extensions found", 0xFFFFFFFF);
    }

    for (Ext &ext : redactor.ext_host.extensions) {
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
  case SidebarViewKind::SHORTCUTS:
    redactor.shortcut_view.Display(ui);
    break;
  }
}

void PutSidebar(Redactor &redactor, UiBuilder &ui, SidebarViewKind view)
{
  if (!redactor.show_sidebar) {
    return;
  }

  ui.BeginColumn();
    ui.SetDims(ui.DimPx(400), ui.DimProp(1));
    ui.SetColor(0x333333FF);
    ui.SetBorder(0, 0, 0, 0x444444FF);
    ui.BeginRow();
      ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());

      ui.BeginRow();
        ui.SetPadding(6, 6);
        switch (view) {
        case SidebarViewKind::FILE_TREE:
          ui.MediaText("font.ui", "File Tree", 0xFFFFFFFF);
          break;
        case SidebarViewKind::DOCTOR:
          ui.MediaText("font.ui", "Doctor", 0xFFFFFFFF);
          break;
        case SidebarViewKind::EXTENSIONS:
          ui.MediaText("font.ui", "Extensions", 0xFFFFFFFF);
          break;
        case SidebarViewKind::SHORTCUTS:
          ui.MediaText("font.ui", "Shortcuts", 0xFFFFFFFF);
          break;
        }
      ui.End();

      ui.Spring(1);

      if (PutIconButton(ui, "img.icons.file_tree", 21, "file_tree", redactor.sidebar_view==SidebarViewKind::FILE_TREE)) {
        redactor.sidebar_view = SidebarViewKind::FILE_TREE;
      }
      if (PutIconButton(ui, "img.icons.doctor", 21, "doctor", redactor.sidebar_view==SidebarViewKind::DOCTOR)) {
        redactor.sidebar_view = SidebarViewKind::DOCTOR;
      }
      if (PutIconButton(ui, "img.icons.extensions", 21, "extensions", redactor.sidebar_view==SidebarViewKind::EXTENSIONS)) {
        redactor.sidebar_view = SidebarViewKind::EXTENSIONS;
      }
      if (PutIconButton(ui, "img.icons.expand", 21, "shortcuts", redactor.sidebar_view==SidebarViewKind::SHORTCUTS)) {
        redactor.sidebar_view = SidebarViewKind::SHORTCUTS;
      }

      ui.SetBorder(0, 0x444444FF, 0, 0);
    ui.End();
    ui.BeginColumn();
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      PutSidebarView(redactor, ui, view);
    ui.End();
  ui.End();
}

Redactor::Redactor(std::span<char*> args)
{
  this->shortcut_view.Register(Shortcut::Parse("ctrl+S"), "Save");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+O"), "Open");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+N"), "New");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+W"), "Close");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+A"), "Select All");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+C"), "Copy");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+X"), "Cut");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+V"), "Paste");
  this->shortcut_view.Register(Shortcut::Parse("ctrl+Z"), "Undo");
  this->shortcut_view.Register(Shortcut::Parse("alt+UP"), "Move Line Up");
  this->shortcut_view.Register(Shortcut::Parse("alt+DOWN"), "Move Line Down");

  SDL_SetAppMetadata("Redactor", "1.0", "com.redactor.redactor");

  AssertSDL(SDL_Init(SDL_INIT_VIDEO), "Couldn't initialize SDL");

  AssertSDL(SDL_CreateWindowAndRenderer("redactor", 1280, 720, SDL_WINDOW_MOUSE_FOCUS|SDL_WINDOW_RESIZABLE|SDL_WINDOW_BORDERLESS, &this->sdl_window, &this->sdl_renderer), "Couldn't create window/renderer");
  SDL_SetRenderVSync(this->sdl_renderer, 1);
  AssertSDL(TTF_Init(), "Couldn't initialize SDL_ttf");
  this->sdl_textengine = TTF_CreateRendererTextEngine(this->sdl_renderer);
  AssertSDL(this->sdl_textengine, "Couldn't create text engine");
  SDL_SetRenderDrawBlendMode(this->sdl_renderer, SDL_BLENDMODE_BLEND);
  SDL_StartTextInput(this->sdl_window);
  SDL_SetWindowMinimumSize(this->sdl_window, 400, 200);
  auto config_result = Config::Load("redactor.toml");

  if (std::holds_alternative<Config::Error>(config_result)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Error loading config", std::get<Config::Error>(config_result).c_str(), NULL);
    exit(1);
  }

  this->config = std::move(std::get<Config>(config_result));
  for (const auto &context : this->config.enabled_contexts) {
    Doctor::EnableContext(context);
  }

  this->gfx = GfxRenderer::Create(this->sdl_renderer, this->sdl_window, this->sdl_textengine);
  this->res = ResLoader::Create();
  this->res.AddFont("font.ui", this->config.font_ui, 20);
  this->res.AddFont("font.code", this->config.font_code, 20);
  this->res.AddImage("img.icons", "assets/icons2.png");

  this->res.AddSubImage("img.icons.close",        "img.icons", {64*2,  0, 64, 64});
  this->res.AddSubImage("img.icons.maximize",     "img.icons", {64*1,  0, 64, 64});
  this->res.AddSubImage("img.icons.minimize",     "img.icons", {64*0,  0, 64, 64});
  this->res.AddSubImage("img.icons.sidebar.on",   "img.icons", {64*3,  0, 64, 64});
  this->res.AddSubImage("img.icons.sidebar.off",  "img.icons", {64*4,  0, 64, 64});
  this->res.AddSubImage("img.icons.expand",       "img.icons", {64*5,  0, 64, 64});
  this->res.AddSubImage("img.icons.doctor",       "img.icons", {64*8,  0, 64, 64});
  this->res.AddSubImage("img.icons.file_tree",    "img.icons", {64*11, 0, 64, 64});
  this->res.AddSubImage("img.icons.autocomplete", "img.icons", {64*5,  0, 64, 64});
  this->res.AddSubImage("img.icons.collapse",     "img.icons", {64*0,  0, 64, 64});
  this->res.AddSubImage("img.icons.extensions",   "img.icons", {64*6,  0, 64, 64});
  this->res.AddSubImage("img.icons.term",         "img.icons", {64*7,  0, 64, 64});
  this->res.AddSubImage("img.icons.open_file",    "img.icons", {64*9,  0, 64, 64});
  this->res.AddSubImage("img.icons.open_empty",   "img.icons", {64*5,  0, 64, 64});
  this->res.AddSubImage("img.icons.open_dir",     "img.icons", {64*10, 0, 64, 64});
  this->res.AddSubImage("img.icons.info",         "img.icons", {64*12, 0, 64, 64});
  this->res.AddSubImage("img.icons.error",        "img.icons", {64*2, 0, 64, 64});
  this->res.AddSubImage("img.icons.warning",      "img.icons", {64*8, 0, 64, 64});

  this->res.AddImage("img.logo", "assets/logo.png");
  this->res.Load(this->sdl_renderer);
  this->focus = FocusManager::Create();
  this->editor_controller.SetResources(this->res.pack);

  this->scale = this->config.ui_scale;
  this->font_scale = 1.0;
  this->ext_host.LoadDirectory("extensions");
  this->lsp_service = new LspService({
    {"clangd",
      {{".c", "c"}, {".cpp", "cpp"}, {".h", "cpp"}, {".hpp", "cpp"}, {".cxx", "cpp"}, {".cc", "cpp"}},
      {"clangd"}},
    {"vtsls",
      {{".ts", "typescript"}, {".tsx", "typescriptreact"}, {".js", "javascript"}, {".jsx", "javascriptreact"}},
  #ifdef _WIN32
      {"cmd", "/C", "vtsls", "--stdio"}},
  #else
      {"vtsls", "--stdio"}},
  #endif
  });

  auto term_colorscheme_result = this->config.GetTermColorscheme();
  if (std::holds_alternative<Config::Error>(term_colorscheme_result)) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Error loading colorscheme for terminal", std::get<Config::Error>(term_colorscheme_result).c_str(), NULL);
    exit(1);
  }

  this->hl = HighlightScopes(this->config.GetHighlightScopes());
  this->terminal_ui = new TerminalUI(this->config.terminal_cmd, std::get<TermColorscheme>(term_colorscheme_result));

  TryOpenFile(*this, "");

  SDL_SetWindowHitTest(this->sdl_window, HitTest, this);

  auto diff = FS::ReadRawFileString("test_diff.diff");

  Doctor::LogInfo("argc: %d", args.size());

  if (args.size() == 2) {
    auto root_object =  std::string(args[1]);
    if (FS::IsDir(root_object)) {
      Doctor::LogInfo("Root dir: %s\n", root_object.c_str());
      this->file_tree = FileTree(root_object);
    } else {
      Doctor::LogInfo("File: %s\n", root_object.c_str());
      this->open_file_que.Send({(U8*)root_object.data(), root_object.size()});
    }
  }
}

Redactor::~Redactor()
{
  open_file_que.Del();
  delete lsp_service;

  SDL_DestroyRenderer(sdl_renderer);
  SDL_DestroyWindow(sdl_window);
}

auto Redactor::Event(SDL_Event &event) -> SDL_AppResult
{
  if (event.type == SDL_EVENT_QUIT) {
    return SDL_APP_SUCCESS;
  }

  if (event.type == SDL_EVENT_WINDOW_RESIZED) {
    this->gfx.Resize();
  }

  if (event.type == SDL_EVENT_MOUSE_MOTION) {
    this->focus.EventMouseMove(event.motion.x, event.motion.y);
  }

  if (event.type == SDL_EVENT_MOUSE_WHEEL) {
    this->focus.EventMouseWheel(event.wheel.y);
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
    this->focus.EventMouseDown();
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
    this->focus.EventMouseUp();
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
    this->context_menu_open = false;
  }

  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_RIGHT) {
    this->context_menu_open = true;
    this->context_menu_pos = Vector2f{event.button.x, event.button.y};
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_EQUALS && event.key.mod & SDL_KMOD_CTRL) {
    this->scale += 0.1;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_MINUS && event.key.mod & SDL_KMOD_CTRL) {
    this->scale -= 0.1;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_S && event.key.mod & SDL_KMOD_CTRL) {
    SaveFile(*this);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_N && event.key.mod & SDL_KMOD_CTRL) {
    OpenFile(*this, "");
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_O && event.key.mod & SDL_KMOD_CTRL) {
    OpenFileDialog(*this);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_W && event.key.mod & SDL_KMOD_CTRL) {
    CloseTab(*this, this->editor_controller.selected_editor);
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_P && event.key.mod & SDL_KMOD_CTRL) {
    this->action_menu_open = !this->action_menu_open;
  }

  if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_Z && event.key.mod & SDL_KMOD_CTRL) {
    this->GetEditor()->Undo();
  }

  if (this->show_term) {
    if (!this->terminal_ui->Event(event)) {
      if (this->GetEditor())
        this->GetEditor()->Event(event, this->res.pack);
    }
  } else {
    if (this->GetEditor())
      this->GetEditor()->Event(event, this->res.pack);
  }

  this->scale = Math::Clamp(this->scale, 0.25f, 10.0f);

  return SDL_APP_CONTINUE;
}

static void PutTitleBar(Redactor &redactor, UiBuilder &ui)
{
  ui.BeginRow();
    ui.SetID("titlebar");
    // HACK!!
    redactor.titlebar_hash = ui.current->hash;
    ui.SetBorder(0, 0x444444FF, 0, 0);
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetAlign(0.0f, 0.5f);
    ui.BeginRow();
      ui.SetPadding(0, 0);
      ui.BeginRow();
        ui.SetPadding(10, 0);
        ui.SetAlign(0.0f, 0.5f);
        ui.BeginRow();
          ui.SetPadding(5, 5);
          ui.MediaImage("img.logo", 24);
        ui.End();
      ui.End();
    ui.End();

    if (PutIconButton(ui, "img.icons.open_empty", 21, "new_empty")) {
      OpenEmptyFile(redactor);
    }
    if (PutIconButton(ui, "img.icons.open_file", 21, "open_file")) {
      OpenFileDialog(redactor);
    }
    if (PutIconButton(ui, "img.icons.open_dir", 21, "open_dir")) {
      OpenFolderDialog(redactor);
    }

    IZ tab_closed=-1;
    {
      TabView tab_view{ui};

      IZ i=0;
      for (auto &editor : redactor.editor_controller.editors) {
        std::string title = "<scratch>";
        if (editor->file_target.is_file) {
          title = FS::GetFileName(editor->file_target.filename);
        }
        if (editor->is_dirty) {
          title += "*";
        }

        switch (tab_view.Put(title, i==redactor.editor_controller.selected_editor)) {
          case TabView::Action::SELECT:
            redactor.editor_controller.selected_editor = i;
            break;
          case TabView::Action::CLOSE:
            tab_closed=i;
            break;
          default:
            break;
        }
        i++;
      }
    }

    if (tab_closed != -1) {
      CloseTab(redactor, tab_closed);
    }

    const char *SIDEBAR_ICON = redactor.show_sidebar
      ? "img.icons.sidebar.on"
      : "img.icons.sidebar.off";
    if (PutIconButton(ui, SIDEBAR_ICON, 21, "sidebar")) {
      redactor.show_sidebar = !redactor.show_sidebar;
    }
    if (PutIconButton(ui, "img.icons.term", 21, "termbtn")) {
      redactor.show_term = !redactor.show_term;
      redactor.terminal_ui->is_focused = redactor.show_term;
      if (redactor.GetEditor()) {
        redactor.GetEditor()->is_focused = !redactor.show_term;
      }
    }

    ui.BeginRow();
      ui.SetPadding(10, 10);
    ui.End();
    if (PutIconButton(ui, "img.icons.minimize", 21, "minimize")) {
      SDL_MinimizeWindow(redactor.sdl_window);
    }
    if (PutIconButton(ui, "img.icons.maximize", 21, "maximize")) {
      MaximizeOrRestore(redactor.sdl_window);
    }
    if (PutIconButton(ui, "img.icons.close", 21, "close")) {
      redactor.quit = true;
    }
  ui.End();
}

static void PutEditorArea(Redactor &redactor, UiBuilder &ui)
{
  ui.BeginScreen();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.BeginRow();
      ui.SetID("editor");
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      ui.SetColor(redactor.hl.GetOr(redactor.hl.Map("editor.background"), {0x222222FF}).color);
      ui.SetBorder(0, 0, 0, 0x444444FF);
      if (!redactor.GetEditor()) {
        ui.SetAlign(0.5, 0.5);
        ui.MediaText("font.ui", "Nothing open yet", 0xAAAAAAFF);
      }
    ui.End();
    if (redactor.GetEditor()) {
      ui.BeginRow();
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        ui.SetPadding(10, 10);
        ui.SetAlign(1.0f, 1.0f);
        ui.BeginRow();
          ui.SetColor(0x333333FF);
          ui.SetBorder(0x444444FF);
          if (redactor.GetEditor()->is_table) {
            if (Button(ui, "Table View")) {
              redactor.GetEditor()->ToggleTableView(redactor.res.pack);
            }
          }
          if (PutIconButton(ui, "img.icons.expand", 21, "expand")) {
            redactor.font_scale += 0.1;
          }
          if (PutIconButton(ui, "img.icons.collapse", 21, "collapse")) {
            redactor.font_scale -= 0.1;
          }
          redactor.font_scale = Math::Clamp(redactor.font_scale, 0.25f, 4.0f);
        ui.End();
      ui.End();
    }
  ui.End();
}

static void PutTerminalArea(Redactor &redactor, UiBuilder &ui)
{
  if (redactor.show_term) {
    ui.BeginRow();
      ui.SetPadding(10, 10);
      ui.SetBorder(0x444444FF, 0, 0, 0);
      ui.SetDims(ui.DimProp(1.0f), ui.DimPx(300));
      ui.BeginRow();
        ui.SetID("term");
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
      ui.End();
    ui.End();
  }
}

static void PutStatusBar(Redactor &redactor, UiBuilder &ui)
{
  if (redactor.GetEditor()) {
    StatusBar status_bar(ui);
    switch (redactor.GetEditor()->doc_info.line_ending) {
    case DocLineEndings::CR: status_bar.Add("CR"); break;
    case DocLineEndings::CRLF: status_bar.Add("CRLF"); break;
    case DocLineEndings::LF: status_bar.Add("LF"); break;
    case DocLineEndings::UNKNOWN: status_bar.Add("UNK"); break;
    }

    switch (redactor.GetEditor()->doc_info.indent_style) {
    case DocIndentStyle::TABS:
      status_bar.Add("Tabs");
      break;
    case DocIndentStyle::SPACES:
      status_bar.Add(TempStringBuf::Fmt("Spaces: %u", redactor.GetEditor()->doc_info.indent_size));
      break;
    case DocIndentStyle::UNKNOWN:
      status_bar.Add("Unknown Indent");
      break;
    }
    status_bar.Add(TempStringBuf::Fmt("%u:%u", redactor.GetEditor()->cursor_a.line+1, redactor.GetEditor()->cursor_a.column+1));
  }
}

static void PutCompletions(Redactor &redactor, UiBuilder &ui)
{
  if (redactor.GetEditor()) {
    auto completions = redactor.GetEditor()->GetCompletions();
    if (completions.size() > 0) {
      Rect cursor_rect = redactor.GetEditor()->GetCursorRect(redactor.res.pack);
      ui.BeginScreen();
        ui.SetDims(ui.DimProp(1), ui.DimProp(1));
        ui.SetPadding((cursor_rect.x/redactor.scale), (cursor_rect.y+cursor_rect.h)/redactor.scale);
        ui.BeginColumn();
          ui.SetOverflow(UiOverflow::CLIP, UiOverflow::CLIP);
          for (auto &completion : completions) {
            ui.BeginRow();
              ui.SetPadding(4, 4);
              ui.BeginRow();
                ui.MediaText("font.code", completion, 0xFFFFFFFF);
              ui.End();
            ui.End();
          }
          ui.SetBorder(0x444444FF);
          ui.SetColor(0x333333FF);
        ui.End();
      ui.End();
    }
  }
}

static void PutContextMenu(Redactor &redactor, UiBuilder &ui)
{
  if (redactor.context_menu_open) {
    ui.BeginScreen();
      ui.SetDims(ui.DimProp(1), ui.DimProp(1));
      ui.SetPadding(redactor.context_menu_pos.x/redactor.scale, redactor.context_menu_pos.y/redactor.scale);
      {
        ContextMenu context_menu(ui);
        if (redactor.GetEditor()) {
          if (context_menu.AddButton("Save")) {
            SaveFile(redactor);
          }
          if (context_menu.AddButton("Save As")) {
            SaveFileDialog(redactor);
          }
          if (context_menu.AddButton("Close")) {
            CloseTab(redactor, redactor.editor_controller.selected_editor);
          }
        }
      }
    ui.End();
  }
}

static void PutPopups(Redactor &redactor, UiBuilder &ui)
{
  if (redactor.unsaved_changes) {
    switch (Popup{
      .icon = PopupIcon::WARNING,
      .title = "Unsaved changes",
      .msg = "Are you sure you want to close without saving?",
      .options = {"Yes", "No"},
    }.Display(ui, redactor.res.pack)) {
    case 0:
      redactor.editor_controller.CloseTab(redactor.unsaved_file_index);
      redactor.unsaved_file_index=0;
      redactor.unsaved_changes = false;
      break;
    case 1:
      redactor.unsaved_file_index=0;
      redactor.unsaved_changes = false;
      break;
    }
  }

  if (redactor.unsaved_changes_exit) {
    switch (Popup{
      .icon = PopupIcon::WARNING,
      .title = "Unsaved changes",
      .msg = "Are you sure you want to exit without saving?",
      .options = {"Yes", "No"},
    }.Display(ui, redactor.res.pack)) {
    case 0:
      redactor.editor_controller = {};
      redactor.quit = true;
      redactor.unsaved_changes_exit = false;
      break;
    case 1:
      redactor.quit = false;
      redactor.unsaved_changes_exit = false;
      break;
    }
  }

  if (redactor.error_view.errors.size()) {
    ErrorPopup &first = redactor.error_view.errors[0];
    switch (Popup{
      .icon = PopupIcon::WARNING,
      .title = first.title,
      .msg = first.msg,
      .options = {"OK"},
    }.Display(ui, redactor.res.pack)) {
    case 0:
      redactor.error_view.errors.erase(redactor.error_view.errors.begin());
      break;
    }
  }
}

static void PutActionMenu(Redactor &redactor, UiBuilder &ui)
{
  if (redactor.action_menu_open) {
    ActionMenu action_menu(ui);
    action_menu.PutAction("Save", [&redactor]() {
      SaveFile(redactor);
    });
    action_menu.PutAction("Save As", [&redactor]() {
      SaveFileDialog(redactor);
    });
    action_menu.PutAction("Close", [&redactor]() {
      CloseTab(redactor, redactor.editor_controller.selected_editor);
    });
    redactor.action_menu_open = action_menu.open;
  }
}

static void RenderFrame(Redactor &redactor, UiBuilder &ui)
{
  TTF_SetFontSize(redactor.res.pack.GetFont("font.ui"), redactor.scale*20);
  TTF_SetFontSize(redactor.res.pack.GetFont("font.code"), redactor.scale*20*redactor.font_scale);

  UiBuilderResult ui_result = ui.Leak();
  LayoutResult layout_result = Layout(&ui_result, &redactor.focus, redactor.scale);

  GfxBuilder gfx = GfxBuilder::Begin();

  for (UZ i = 0; i < layout_result.count; i++) {
    LayoutResultObj *obj = &layout_result.results[i];

    if (obj->element->hash != 0) {
      redactor.focus.AddElement(obj->element->hash, obj->rect, obj->clip_rect);
    }

    AddCommandFromLayoutResult(&gfx, obj);

    if (redactor.GetEditor() && obj->element->id == "editor") {
      auto editor = redactor.GetEditor();
      editor->is_hovered = redactor.focus.IsHovered(obj->element->hash);
      editor->SetRect(obj->rect);
      editor->Draw(gfx, redactor.res.pack);
    }
    if (redactor.show_term && obj->element->id == "term") {
      redactor.terminal_ui->is_focused = redactor.focus.IsFocused(obj->element->hash);
      redactor.terminal_ui->SetViewport(obj->rect, redactor.res.pack);
      redactor.terminal_ui->Draw(redactor.res.pack, gfx);
    }
  }

  GfxBuffer *gfx_buffer = gfx.End();
  redactor.gfx.Render(gfx_buffer, &redactor.res.pack);
  gfx.Free();
  ui.Free();
  free(layout_result.results);

  SDL_RenderPresent(redactor.sdl_renderer);
}

static void ProcessCommands(Redactor &redactor)
{
  CmdBufRead read(redactor.cmd_buf);
  while (read.HasCmd()) {
    auto cmd = read.GetCmd();
    if (cmd == "editor:save") {
      auto tab_id = read.GetInt();
      auto filename = read.GetStr();
      redactor.editor_controller.SaveAs(tab_id, filename);
    } else {
      Doctor::LogError("Unknown command: %.*s", cmd.size(), cmd.data());
    }
  }
}

auto Redactor::Frame() -> SDL_AppResult
{
  FlushOpenFileQueue(*this);
  this->lsp_service->Update();

  int window_w, window_h;
  SDL_GetWindowSize(this->sdl_window, &window_w, &window_h);

  TTF_SetFontSize(this->res.pack.GetFont("font.ui"), 20);
  TTF_SetFontSize(this->res.pack.GetFont("font.code"), 20);

  this->focus.Clear();

  UiBuilder ui = UiBuilder::BeginRoot(&this->focus, &this->res.pack, window_w/this->scale, window_h/this->scale);
    ui.BeginScreen();
    ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
    ui.SetPadding(1, 1);
    ui.SetBorder(0x444444FF);
    ui.BeginColumn();
      ui.SetColor(0x333333FF);
      ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));

      PutTitleBar(*this, ui);

      ui.BeginRow();
        ui.SetColor(0x222222FF);
        ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
        PutSidebar(*this, ui, this->sidebar_view);
        ui.BeginColumn();
          ui.SetDims(ui.DimProp(1.0f), ui.DimProp(1.0f));
          PutEditorArea(*this, ui);
          PutTerminalArea(*this, ui);
          PutStatusBar(*this, ui);
        ui.End();
      ui.End();
    ui.End();

    PutCompletions(*this, ui);
    PutContextMenu(*this, ui);
    PutPopups(*this, ui);
    PutActionMenu(*this, ui);

    ui.End();
  ui.End();

  RenderFrame(*this, ui);

  if (quit) {
    if (this->editor_controller.IsDirty()) {
      this->unsaved_changes_exit = true;
    } else {
      return SDL_APP_SUCCESS;
    }
  }

  if (this->GetEditor())
    this->GetEditor()->AckFocus();

  ProcessCommands(*this);

  return SDL_APP_CONTINUE;
}

auto Redactor::GetEditor() -> Editor*
{
  return this->editor_controller.GetEditor();
}
