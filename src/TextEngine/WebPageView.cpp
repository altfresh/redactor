#include "WebPageView.hpp"
#include "TextEngine/Editor.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Rpc/JsonRpc.hpp"
#include "LSP/JsonWriter.hpp"
#include "Basics/TempStringBuf.hpp"
#include <filesystem>
#include <vector>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

auto FindWebHelper() -> std::string
{
#ifdef REDACTOR_WEB
  return "";
#else
  namespace fs = std::filesystem;
  std::error_code ec;
  if (const char *env = SDL_getenv("REDACTOR_WEB_HELPER"); env && *env) {
    return fs::exists(env, ec) ? std::string(env) : std::string();
  }
  const char *base = SDL_GetBasePath();
  if (base) {
    for (const char *rel : {"redactor-web", "../tools/redactor-web/target/release/redactor-web"}) {
      fs::path candidate = fs::path(base) / rel;
      if (fs::exists(candidate, ec)) return fs::weakly_canonical(candidate, ec).string();
    }
  }
  if (const char *path = SDL_getenv("PATH")) {
    std::string_view rest = path;
    while (!rest.empty()) {
      size_t colon = rest.find(':');
      std::string_view dir = rest.substr(0, colon);
      rest = colon == std::string_view::npos ? std::string_view() : rest.substr(colon + 1);
      if (dir.empty()) continue;
      fs::path candidate = fs::path(dir) / "redactor-web";
      if (fs::exists(candidate, ec)) return candidate.string();
    }
  }
  return "";
#endif
}

WebPageView::WebPageView() : ContentView(KIND)
{
  this->tex_ids[0] = TempStringBuf::Fmt("web.view.%016llx.0", (unsigned long long)this).data;
  this->tex_ids[1] = TempStringBuf::Fmt("web.view.%016llx.1", (unsigned long long)this).data;
}

WebPageView::~WebPageView()
{
  if (this->pack) {
    this->Close(*this->pack);
  } else {
    this->Stop();
  }
}

auto WebPageView::Open(Editor &editor, std::string_view start_url) -> void
{
  // No file name: saving, sessions and the back/forward history all skip
  // editors without one. The tab shows TabTitle() instead.
  editor.file_target.filename.clear();
  editor.file_target.is_file = false;
  editor.read_only = true;
  this->url = std::string(start_url);
  this->address.buf = this->url;
  this->address.cursor = this->address.buf.size();
  // The helper starts on first draw, when the page's size is known.
}

auto WebPageView::TabTitle() const -> std::string
{
  if (!this->title.empty()) return this->title;
  if (!this->url.empty()) return this->url;
  return "New Tab";
}

auto WebPageView::Close(ResourcePack &resources) -> void
{
  this->Stop();
  resources.RemoveTexture(this->tex_ids[0]);
  resources.RemoveTexture(this->tex_ids[1]);
  this->tex_w[0] = this->tex_w[1] = 0;
  this->front = -1;
}

auto WebPageView::Start(ResourcePack &res, I32 width, I32 height, F32 scale) -> void
{
  (void)res;
  std::vector<std::string> command = this->helper_command;
  if (command.empty()) {
    std::string helper = FindWebHelper();
    if (!helper.empty()) command.push_back(helper);
  }
  if (command.empty()) {
    this->error_msg = "The web view needs the redactor-web helper. Build it with\n"
                      "  cargo build --release --manifest-path tools/redactor-web/Cargo.toml\n"
                      "or point REDACTOR_WEB_HELPER at it.";
    return;
  }
  std::error_code ec;
  std::filesystem::path dir = std::filesystem::temp_directory_path(ec);
  if (const char *runtime = SDL_getenv("XDG_RUNTIME_DIR"); runtime && *runtime) dir = runtime;
  this->frame_path = (dir / TempStringBuf::Fmt("redactor-web-%llu-%016llx.rgba",
    (unsigned long long)SDL_GetTicksNS(), (unsigned long long)this).data).string();

  auto args = RefCnt<std::vector<std::string>>::Make(std::move(command));
  args->push_back("--frame-file");
  args->push_back(this->frame_path);
  args->push_back("--width");
  args->push_back(std::to_string(width));
  args->push_back("--height");
  args->push_back(std::to_string(height));
  args->push_back("--scale");
  args->push_back(TempStringBuf::Fmt("%.3f", scale).data);
  if (!this->url.empty()) args->push_back(this->url);
  this->rpc = Box<JsonRpc>::Make(std::move(args), JsonRpcFraming::NEWLINE);
  this->sent_w = width;
  this->sent_h = height;
  this->sent_scale = scale;
  this->sent_focus = false;
  this->error_msg.clear();
}

auto WebPageView::Stop() -> void
{
  if (this->rpc) {
    this->Send("{\"cmd\":\"quit\"}");
    this->rpc = Box<JsonRpc>();
  }
  if (!this->frame_path.empty()) {
    std::error_code ec;
    std::filesystem::remove(this->frame_path, ec);
    this->frame_path.clear();
  }
}

auto WebPageView::Restart() -> void
{
  this->Stop();
  this->error_msg.clear();
  this->loading = false;
  // Draw starts a new helper.
}

auto WebPageView::Send(const std::string &json) -> void
{
  // Once the process is gone, sending would start it again with the old arguments.
  if (!this->rpc || this->rpc->HasExited()) return;
  this->rpc->SendRaw(json);
}

static auto _EscapeUrlQuery(std::string_view text) -> std::string
{
  std::string out;
  for (unsigned char c : text) {
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    } else if (c == ' ') {
      out += '+';
    } else {
      out += TempStringBuf::Fmt("%%%02X", c).data;
    }
  }
  return out;
}

auto WebPageView::Navigate(std::string_view input) -> void
{
  while (!input.empty() && isspace((unsigned char)input.front())) input.remove_prefix(1);
  while (!input.empty() && isspace((unsigned char)input.back())) input.remove_suffix(1);
  if (input.empty()) return;

  std::string target;
  bool has_scheme = input.find("://") != std::string_view::npos || input.starts_with("about:") || input.starts_with("data:");
  if (has_scheme) {
    target = std::string(input);
  } else if (input.starts_with("/")) {
    target = "file://" + std::string(input);
  } else if (input.find(' ') == std::string_view::npos && input.starts_with("localhost")) {
    target = "http://" + std::string(input);
  } else if (input.find(' ') == std::string_view::npos && input.find('.') != std::string_view::npos) {
    target = "https://" + std::string(input);
  } else {
    target = "https://html.duckduckgo.com/html/?q=" + _EscapeUrlQuery(input);
  }

  this->url = target;
  this->address.buf = target;
  this->address.cursor = target.size();
  if (!this->rpc || this->rpc->HasExited()) {
    // Not started yet, or gone: the next draw starts the helper at `url`.
    this->Restart();
    return;
  }
  JsonWriter w;
  w.BeginObject();
  w.Key("cmd").String("load");
  w.Key("url").String(target);
  w.EndObject();
  this->Send(w.ToString());
}

auto WebPageView::Back() -> void { this->Send("{\"cmd\":\"back\"}"); }
auto WebPageView::Forward() -> void { this->Send("{\"cmd\":\"forward\"}"); }

auto WebPageView::Reload() -> void
{
  if (this->rpc && this->rpc->HasExited()) {
    this->Restart();
    return;
  }
  this->Send("{\"cmd\":\"reload\"}");
}

auto WebPageView::TakeFrame(ResourcePack &res, I32 width, I32 height) -> void
{
#ifdef _WIN32
  (void)res; (void)width; (void)height;
#else
  if (width <= 0 || height <= 0 || this->frame_path.empty() || !res.renderer) return;
  int back = this->front < 0 ? 0 : 1 - this->front;
  if (this->tex_w[back] != width || this->tex_h[back] != height) {
    SDL_Texture *tex = SDL_CreateTexture(res.renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, width, height);
    if (!tex) return;
    res.AddTexture(this->tex_ids[back], tex);
    this->pack = &res;
    this->tex_w[back] = width;
    this->tex_h[back] = height;
  }
  ResourceImage *img = res.GetImage(this->tex_ids[back]);
  if (!img || !img->texture) return;

  int fd = open(this->frame_path.c_str(), O_RDONLY);
  if (fd < 0) return;
  void *pixels = nullptr;
  int pitch = 0;
  if (SDL_LockTexture(img->texture, nullptr, &pixels, &pitch)) {
    size_t row = (size_t)width * 4;
    bool ok = true;
    if ((size_t)pitch == row) {
      ok = pread(fd, pixels, row * height, 0) == (ssize_t)(row * height);
    } else {
      for (I32 y = 0; y < height && ok; y++) {
        ok = pread(fd, (U8 *)pixels + (size_t)y * pitch, row, (off_t)(row * y)) == (ssize_t)row;
      }
    }
    SDL_UnlockTexture(img->texture);
    if (ok) this->front = back;
  }
  close(fd);
#endif
}

auto WebPageView::Pump(ResourcePack &res) -> void
{
  if (!this->rpc) return;
  MsgQue::Packet packet;
  // Read the queue directly: RecvRaw would restart a helper that exited.
  while (this->rpc->shared->msg_out.Peek(packet)) {
    JsonDocument doc(cJSON_ParseWithLength((const char *)packet.data(), packet.size()));
    if (!doc.root) continue;
    const char *ev = cJSON_GetStringValue(cJSON_GetObjectItem(doc.root, "ev"));
    if (!ev) continue;
    std::string_view kind = ev;
    auto str = [&](const char *key) -> std::string {
      const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(doc.root, key));
      return v ? v : "";
    };
    auto num = [&](const char *key) -> I32 {
      cJSON *v = cJSON_GetObjectItem(doc.root, key);
      return cJSON_IsNumber(v) ? (I32)v->valuedouble : 0;
    };
    auto flag = [&](const char *key) -> bool { return cJSON_IsTrue(cJSON_GetObjectItem(doc.root, key)); };

    if (kind == "frame") {
      this->TakeFrame(res, num("width"), num("height"));
      this->Send("{\"cmd\":\"frame_done\"}");
    } else if (kind == "url") {
      this->url = str("url");
      if (!this->address.focused) {
        this->address.buf = this->url;
        this->address.cursor = this->address.buf.size();
        this->address.sel_start = (size_t)-1;
      }
    } else if (kind == "title") {
      this->title = str("title");
    } else if (kind == "load") {
      this->loading = str("status") != "complete";
    } else if (kind == "history") {
      this->can_go_back = flag("can_go_back");
      this->can_go_forward = flag("can_go_forward");
    } else if (kind == "cursor") {
      this->cursor = str("cursor");
    } else if (kind == "crashed") {
      this->error_msg = "The page crashed: " + str("reason");
    } else if (kind == "error") {
      SDL_Log("redactor-web: %s", str("message").c_str());
    }
  }

  if (this->rpc->HasExited() && this->error_msg.empty()) {
    std::vector<std::string> lines;
    this->rpc->shared->TakeStderr(lines);
    this->error_msg = "The web helper exited.";
    if (!lines.empty()) this->error_msg += "\n" + lines.back();
    this->error_msg += "\nReload (F5) to start it again.";
    this->loading = false;
  }
}

auto WebPageView::UseResources(ResourcePack &res) -> void
{
  if (!this->pack || this->pack == &res) return;
  I32 width = this->front >= 0 ? this->tex_w[this->front] : 0;
  I32 height = this->front >= 0 ? this->tex_h[this->front] : 0;
  for (const std::string &id : this->tex_ids) this->pack->RemoveTexture(id);
  this->tex_w[0] = this->tex_w[1] = 0;
  this->tex_h[0] = this->tex_h[1] = 0;
  this->front = -1;
  this->pack = nullptr;
  this->TakeFrame(res, width, height); // the helper's last frame is still in its file
}

auto WebPageView::Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void
{
  this->page = view;
  if (!this->error_msg.empty() && !this->rpc) {
    gfx.AddRect(0x181818FF, view);
    gfx.AddText("font.ui", this->error_msg, 0xF7768EFF, {view.x + 20, view.y + 20, 0, 0});
    return;
  }
  I32 width = (I32)view.w;
  I32 height = (I32)view.h;
  if (width <= 0 || height <= 0) return;

  F32 scale = 1.0f;
  if (SDL_Window *win = res.renderer ? SDL_GetRenderWindow(res.renderer) : nullptr) {
    F32 display = SDL_GetWindowDisplayScale(win);
    if (display > 0) scale = display;
  }

  // Not before there is an address: the helper then starts at it. Servo's own
  // first, blank page would replace a `load` sent while that is still loading.
  if (!this->rpc) {
    if (!this->url.empty()) this->Start(res, width, height, scale);
  } else if (width != this->sent_w || height != this->sent_h || scale != this->sent_scale) {
    JsonWriter w;
    w.BeginObject();
    w.Key("cmd").String("resize");
    w.Key("width").Number(width);
    w.Key("height").Number(height);
    w.Key("scale").Number(scale);
    w.EndObject();
    this->Send(w.ToString());
    this->sent_w = width;
    this->sent_h = height;
    this->sent_scale = scale;
  }

  bool want_focus = editor.is_focused && !this->address.focused;
  if (this->rpc && want_focus != this->sent_focus) {
    this->Send(want_focus ? "{\"cmd\":\"focus\",\"focused\":true}" : "{\"cmd\":\"focus\",\"focused\":false}");
    this->sent_focus = want_focus;
  }

  this->Pump(res);

  gfx.AddRect(0xFFFFFFFF, view);
  if (this->front >= 0) {
    gfx.BeginClip(view);
    gfx.AddImage(this->tex_ids[this->front], {view.x, view.y, (F32)this->tex_w[this->front], (F32)this->tex_h[this->front]}, 0xFFFFFFFF);
    gfx.EndClip();
  }
  if (!this->error_msg.empty()) {
    Rect bar = {view.x, view.y, view.w, 72};
    gfx.AddRect(0x181818F0, bar);
    gfx.AddText("font.ui", this->error_msg, 0xF7768EFF, {view.x + 12, view.y + 8, 0, 0});
  } else if (this->front < 0) {
    gfx.AddText("font.ui", this->url.empty() ? "Type an address above" : "Loading...", 0x666666FF, {view.x + 20, view.y + 20, 0, 0});
  }
}

auto WebPageView::SendMouse(const char *cmd, F32 x, F32 y, int button, bool down) -> void
{
  JsonWriter w;
  w.BeginObject();
  w.Key("cmd").String(cmd);
  w.Key("x").Number(x - this->page.x);
  w.Key("y").Number(y - this->page.y);
  if (button >= 0) {
    w.Key("button").Number(button);
    w.Key("down").Bool(down);
  }
  w.EndObject();
  this->Send(w.ToString());
}

// The DOM key value for keys that don't type text; nullptr for the rest.
static auto _NamedKey(SDL_Keycode key) -> const char *
{
  switch (key) {
  case SDLK_RETURN: case SDLK_KP_ENTER: return "Enter";
  case SDLK_BACKSPACE: return "Backspace";
  case SDLK_TAB: return "Tab";
  case SDLK_ESCAPE: return "Escape";
  case SDLK_DELETE: return "Delete";
  case SDLK_INSERT: return "Insert";
  case SDLK_LEFT: return "ArrowLeft";
  case SDLK_RIGHT: return "ArrowRight";
  case SDLK_UP: return "ArrowUp";
  case SDLK_DOWN: return "ArrowDown";
  case SDLK_HOME: return "Home";
  case SDLK_END: return "End";
  case SDLK_PAGEUP: return "PageUp";
  case SDLK_PAGEDOWN: return "PageDown";
  case SDLK_LSHIFT: case SDLK_RSHIFT: return "Shift";
  case SDLK_LCTRL: case SDLK_RCTRL: return "Control";
  case SDLK_LALT: case SDLK_RALT: return "Alt";
  case SDLK_LGUI: case SDLK_RGUI: return "Meta";
  case SDLK_F1: return "F1";
  case SDLK_F2: return "F2";
  case SDLK_F3: return "F3";
  case SDLK_F4: return "F4";
  case SDLK_F6: return "F6";
  case SDLK_F7: return "F7";
  case SDLK_F8: return "F8";
  case SDLK_F9: return "F9";
  case SDLK_F10: return "F10";
  case SDLK_F11: return "F11";
  case SDLK_F12: return "F12";
  default: return nullptr;
  }
}

auto WebPageView::Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool
{
  (void)res;
  auto in_page = [this](F32 x, F32 y) {
    return x >= this->page.x && x < this->page.x + this->page.w && y >= this->page.y && y < this->page.y + this->page.h;
  };
  switch (event.type) {
  case SDL_EVENT_MOUSE_MOTION: {
    bool inside = in_page(event.motion.x, event.motion.y);
    if (inside || this->mouse_pressed) {
      this->SendMouse("mouse_move", event.motion.x, event.motion.y);
    } else if (this->mouse_inside) {
      this->Send("{\"cmd\":\"mouse_leave\"}");
    }
    this->mouse_inside = inside;
    return inside || this->mouse_pressed;
  }
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP: {
    bool down = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
    if (down && !in_page(event.button.x, event.button.y)) return false;
    if (!down && !this->mouse_pressed) return false;
    int button = event.button.button == SDL_BUTTON_MIDDLE ? 1 : event.button.button == SDL_BUTTON_RIGHT ? 2 : 0;
    if (event.button.button == SDL_BUTTON_X1 && down) { this->Back(); return true; }
    if (event.button.button == SDL_BUTTON_X2 && down) { this->Forward(); return true; }
    this->mouse_pressed = down;
    this->SendMouse("mouse_button", event.button.x, event.button.y, button, down);
    return true;
  }
  case SDL_EVENT_MOUSE_WHEEL: {
    if (!editor.is_hovered || !in_page(event.wheel.mouse_x, event.wheel.mouse_y)) return false;
    // Servo's deltas are pixels, positive revealing what is above or to the left.
    F32 step = 48.0f * (this->sent_scale > 0 ? this->sent_scale : 1.0f);
    JsonWriter w;
    w.BeginObject();
    w.Key("cmd").String("wheel");
    w.Key("x").Number(event.wheel.mouse_x - this->page.x);
    w.Key("y").Number(event.wheel.mouse_y - this->page.y);
    w.Key("dx").Number(-event.wheel.x * step);
    w.Key("dy").Number(event.wheel.y * step);
    w.EndObject();
    this->Send(w.ToString());
    return true;
  }
  case SDL_EVENT_KEY_DOWN:
  case SDL_EVENT_KEY_UP: {
    if (!editor.is_focused || this->address.focused) return false;
    bool down = event.type == SDL_EVENT_KEY_DOWN;
    SDL_Keymod mod = event.key.mod;
    bool chord = mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI);
    std::string key;
    if (const char *named = _NamedKey(event.key.key)) {
      key = named;
    } else if (chord && event.key.key >= 0x20 && event.key.key < 0x7F) {
      // Plain typing arrives as SDL_EVENT_TEXT_INPUT; only shortcuts (Ctrl+A) come as keys.
      char c = (char)event.key.key;
      if (mod & SDL_KMOD_SHIFT) c = (char)toupper((unsigned char)c);
      key = std::string(1, c);
    } else {
      return true; // its text comes as SDL_EVENT_TEXT_INPUT
    }
    JsonWriter w;
    w.BeginObject();
    w.Key("cmd").String("key");
    w.Key("down").Bool(down);
    w.Key("key").String(key);
    w.Key("mods").BeginObject();
    w.Key("ctrl").Bool(mod & SDL_KMOD_CTRL);
    w.Key("shift").Bool(mod & SDL_KMOD_SHIFT);
    w.Key("alt").Bool(mod & SDL_KMOD_ALT);
    w.Key("meta").Bool(mod & SDL_KMOD_GUI);
    w.EndObject();
    w.EndObject();
    this->Send(w.ToString());
    return true;
  }
  case SDL_EVENT_TEXT_INPUT: {
    if (!editor.is_focused || this->address.focused) return false;
    JsonWriter w;
    w.BeginObject();
    w.Key("cmd").String("text");
    w.Key("text").String(event.text.text);
    w.EndObject();
    this->Send(w.ToString());
    return true;
  }
  default:
    return false;
  }
}
