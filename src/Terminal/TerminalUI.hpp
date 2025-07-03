#pragma once
#include "SDL3/SDL_events.h"
#include "Teletype.hpp"
#include "VtWindow.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Gfx/Graphics.hpp"

struct TerminalUI {
  Teletype m_tty;
  VtWindow m_vt;

  TerminalUI();

  auto Event(SDL_Event &event) -> bool;
  auto Write(std::span<U8> bytes) -> void;
  auto Draw(ResourcePack &res, GfxBuilder &gfx) -> void;
};