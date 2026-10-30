#include "WebTabs.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Button.hpp"
#include "Services/CommandRegistry.hpp"
#include "TextEngine/Editor.hpp"

static WebPageView *_ActiveWebView(RedactorWindow &window)
{
  Editor *ed = window.GetEditor();
  return ed && ed->web_view ? ed->web_view.get() : nullptr;
}

void OpenWebTab(RedactorWindow &window, std::string_view url)
{
  RedactorApp &app = *window.app;
  auto editor = Box<Editor>::Make(*app.lsp_service, app.hl, window.res.pack, app.ext_registry);
  editor->web_view = Box<WebPageView>::Make();
  editor->web_view->Open(*editor, "");
  if (url.empty()) {
    editor->web_view->address.focused = true;
  } else {
    editor->web_view->Navigate(url);
  }
  OpenEditorTab(window, std::move(editor));
}

void PutWebToolbar(RedactorWindow &window, UiBuilder &ui, Editor &editor)
{
  (void)window;
  WebPageView &web = *editor.web_view;
  ui.BeginRow();
    ui.SetID("web_toolbar");
    ui.SetDims(ui.DimProp(1.0f), ui.DimAuto());
    ui.SetPadding(6, 4);
    ui.SetAlign(0.0f, 0.5f);
    ui.SetColor(0x252526FF);
    if (Button(ui, "web_back", "<") && web.can_go_back) web.Back();
    ui.InsertGap(4, 0);
    if (Button(ui, "web_forward", ">") && web.can_go_forward) web.Forward();
    ui.InsertGap(4, 0);
    if (Button(ui, "web_reload", "Reload")) web.Reload();
    ui.InsertGap(6, 0);
    web.address.Render(ui, "Search or enter address", true);
  ui.End();
}

bool WebAddressHasKeys(RedactorWindow &window)
{
  WebPageView *web = _ActiveWebView(window);
  return web && web->address.focused;
}

bool WebTabHandleEvent(RedactorWindow &window, SDL_Event &event)
{
  if (!WebAddressHasKeys(window)) return false;
  WebPageView &web = *_ActiveWebView(window);
  if (event.type == SDL_EVENT_KEY_DOWN) {
    SDL_Keycode key = event.key.key;
    if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
      web.address.focused = false;
      web.Navigate(web.address.buf);
      return true;
    }
    if (key == SDLK_ESCAPE) {
      web.address.focused = false;
      web.address.buf = web.url;
      web.address.cursor = web.address.buf.size();
      web.address.sel_start = (size_t)-1;
      return true;
    }
  }
  return web.address.HandleEvent(event);
}

SDL_Cursor *WebTabCursor(RedactorWindow &window, Editor &editor)
{
  if (!editor.web_view) return nullptr;
  const std::string &cursor = editor.web_view->cursor;
  if (cursor == "pointer") return window.cursor_pointer;
  if (cursor == "text") return window.cursor_text;
  if (cursor == "ew_resize") return window.cursor_ew_resize;
  if (cursor == "ns_resize") return window.cursor_ns_resize;
  return window.cursor_default;
}

// The page has the keyboard: a web tab is active and its address bar isn't being typed in.
static bool _PageHasKeys(const CommandContext &ctx)
{
  return ctx.window && _ActiveWebView(*ctx.window) && !ctx.window->TextFieldHasKeys();
}

void RegisterWebCommands(RedactorApp &app)
{
  auto &reg = app.commands;

  reg.Register({
    .id = "web.openUrl",
    .title = "Open URL...",
    .category = "Browser",
    .execute = [](CommandContext &ctx) {
      OpenWebTab(*ctx.window, "");
      return true;
    },
  });

  reg.Register({
    .id = "web.focusAddressBar",
    .title = "Focus Address Bar",
    .category = "Browser",
    .default_shortcut = "Ctrl+L",
    .execute = [](CommandContext &ctx) {
      WebPageView *web = _ActiveWebView(*ctx.window);
      if (!web) return false;
      web->address.focused = true;
      web->address.sel_start = 0;
      web->address.cursor = web->address.buf.size();
      return true;
    },
    .when = [](const CommandContext &ctx) { return ctx.window && _ActiveWebView(*ctx.window); },
  });

  // Before Go Back/Forward and Start Debugging, which get these keys outside web tabs.
  reg.Register({
    .id = "web.back",
    .title = "Back",
    .category = "Browser",
    .default_shortcut = "Alt+Left",
    .execute = [](CommandContext &ctx) {
      WebPageView *web = _ActiveWebView(*ctx.window);
      if (!web) return false;
      web->Back();
      return true;
    },
    .when = _PageHasKeys,
  });

  reg.Register({
    .id = "web.forward",
    .title = "Forward",
    .category = "Browser",
    .default_shortcut = "Alt+Right",
    .execute = [](CommandContext &ctx) {
      WebPageView *web = _ActiveWebView(*ctx.window);
      if (!web) return false;
      web->Forward();
      return true;
    },
    .when = _PageHasKeys,
  });

  reg.Register({
    .id = "web.reload",
    .title = "Reload",
    .category = "Browser",
    .default_shortcut = "F5",
    .execute = [](CommandContext &ctx) {
      WebPageView *web = _ActiveWebView(*ctx.window);
      if (!web) return false;
      web->Reload();
      return true;
    },
    .when = _PageHasKeys,
  });
}
