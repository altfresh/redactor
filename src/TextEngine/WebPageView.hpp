#pragma once

#include "Basics/Box.hpp"
#include "Basics/Math.hpp"
#include "Basics/Types.hpp"
#include "Gfx/Graphics.hpp"
#include "TextEngine/ContentView.hpp"
#include "UI/TextInput.hpp"
#include <SDL3/SDL.h>
#include <string>
#include <vector>

struct Editor;
struct ResourcePack;
struct JsonRpc;

// A web page in a tab. The page is rendered by the redactor-web helper
// (tools/redactor-web, Servo), which this starts on first draw and talks to
// with one JSON object per line. The helper writes each frame's RGBA pixels to
// a file and says so; the view copies them into a texture and answers
// frame_done, after which the helper may write the next one.
struct WebPageView : ContentView
{
  static constexpr ContentKind KIND = ContentKind::WEB;

  // What the helper last reported.
  std::string url;
  std::string title;
  bool loading = false;
  bool can_go_back = false;
  bool can_go_forward = false;
  std::string cursor = "default";
  // Shown in place of the page: the helper is missing or it exited.
  std::string error_msg;
  // The address bar above the page (drawn by the window, see PutWebToolbar).
  TextInput address;
  // The helper to run, if not FindWebHelper()'s (tests run a fake one).
  std::vector<std::string> helper_command;

  WebPageView();
  // Stops the helper and frees the textures, from the pack they went in.
  ~WebPageView() override;

  auto Open(Editor &editor, std::string_view url) -> void;
  // The page title, else its URL, for the tab.
  auto TabTitle() const -> std::string;
  auto Close(ResourcePack &resources) -> void;
  auto Draw(Editor &editor, Rect view, GfxBuilder &gfx, ResourcePack &res) -> void override;
  auto Event(Editor &editor, SDL_Event &event, ResourcePack &res) -> bool override;
  auto UseResources(ResourcePack &res) -> void override;

  // Loads what was typed in the address bar: a URL, a host name or a search.
  auto Navigate(std::string_view input) -> void;
  auto Back() -> void;
  auto Forward() -> void;
  auto Reload() -> void;
  // After the helper exited: start a new one at the last URL.
  auto Restart() -> void;
  auto HasPage() const -> bool { return this->front >= 0; }

private:
  Box<JsonRpc> rpc;
  ResourcePack *pack = nullptr;  // where the textures are, once there are any
  std::string frame_path;
  // Two textures, drawn in turn: the screen cache redraws a cell only when its
  // draw commands change, and a texture updated in place draws the same.
  std::string tex_ids[2];
  I32 tex_w[2] = {0, 0};
  I32 tex_h[2] = {0, 0};
  int front = -1;
  // What the helper was last told, to send only changes.
  I32 sent_w = 0;
  I32 sent_h = 0;
  F32 sent_scale = 0;
  bool sent_focus = false;
  bool mouse_inside = false;
  bool mouse_pressed = false;
  Rect page;

  auto Start(ResourcePack &res, I32 width, I32 height, F32 scale) -> void;
  auto Stop() -> void;
  auto Send(const std::string &json) -> void;
  auto Pump(ResourcePack &res) -> void;
  auto TakeFrame(ResourcePack &res, I32 width, I32 height) -> void;
  auto SendMouse(const char *cmd, F32 x, F32 y, int button = -1, bool down = false) -> void;
};

// The helper binary: $REDACTOR_WEB_HELPER, next to redactor, the repo's
// tools/redactor-web build, or on PATH. Empty if there is none.
auto FindWebHelper() -> std::string;
