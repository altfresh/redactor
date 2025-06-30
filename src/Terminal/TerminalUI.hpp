#pragma once
#include "Teletype.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Gfx/Graphics.hpp"

class TerminalUI {
  Teletype tty;

public:
  TerminalUI();

  auto Draw(ResourcePack &res, GfxBuilder &gfx) -> void;
};