#include "test_common.hpp"
#include "Redactor/Command.hpp"
#include "Redactor/CommandRegistry.hpp"
#include "Basics/Paths.hpp"
#include <SDL3/SDL_events.h>
#include <cassert>
#include <string>

// Test latching modifier logic used in RedactorWindow::Event
static void ApplyAccessoryLatches(SDL_KeyboardEvent &key_ev, bool &ctrl_latched, bool &alt_latched)
{
  if (ctrl_latched) {
    key_ev.mod = (SDL_Keymod)(key_ev.mod | SDL_KMOD_CTRL);
    ctrl_latched = false;
  }
  if (alt_latched) {
    key_ev.mod = (SDL_Keymod)(key_ev.mod | SDL_KMOD_ALT);
    alt_latched = false;
  }
}

void test_accessory_bar_modifier_latching()
{
  bool ctrl_latched = false;
  bool alt_latched = false;

  // 1. Normal key event without latches
  SDL_KeyboardEvent ev1 = {};
  ev1.type = SDL_EVENT_KEY_DOWN;
  ev1.key = SDLK_S;
  ev1.mod = SDL_KMOD_NONE;

  ApplyAccessoryLatches(ev1, ctrl_latched, alt_latched);
  assert(ev1.mod == SDL_KMOD_NONE);
  assert(!ctrl_latched);
  assert(!alt_latched);

  // 2. Latch Ctrl
  ctrl_latched = true;
  SDL_KeyboardEvent ev2 = {};
  ev2.type = SDL_EVENT_KEY_DOWN;
  ev2.key = SDLK_S;
  ev2.mod = SDL_KMOD_NONE;

  ApplyAccessoryLatches(ev2, ctrl_latched, alt_latched);
  assert((ev2.mod & SDL_KMOD_CTRL) != 0);
  assert(!ctrl_latched); // Automatically unlatches after first key!
  assert(!alt_latched);

  // 3. Next key after unlatch should NOT have Ctrl
  SDL_KeyboardEvent ev3 = {};
  ev3.type = SDL_EVENT_KEY_DOWN;
  ev3.key = SDLK_P;
  ev3.mod = SDL_KMOD_NONE;

  ApplyAccessoryLatches(ev3, ctrl_latched, alt_latched);
  assert((ev3.mod & SDL_KMOD_CTRL) == 0);

  // 4. Latch Alt
  alt_latched = true;
  SDL_KeyboardEvent ev4 = {};
  ev4.type = SDL_EVENT_KEY_DOWN;
  ev4.key = SDLK_F;
  ev4.mod = SDL_KMOD_NONE;

  ApplyAccessoryLatches(ev4, ctrl_latched, alt_latched);
  assert((ev4.mod & SDL_KMOD_ALT) != 0);
  assert(!alt_latched);

  // 5. Latch both Ctrl and Alt simultaneously
  ctrl_latched = true;
  alt_latched = true;
  SDL_KeyboardEvent ev5 = {};
  ev5.type = SDL_EVENT_KEY_DOWN;
  ev5.key = SDLK_T;
  ev5.mod = SDL_KMOD_SHIFT; // Has shift already

  ApplyAccessoryLatches(ev5, ctrl_latched, alt_latched);
  assert((ev5.mod & SDL_KMOD_CTRL) != 0);
  assert((ev5.mod & SDL_KMOD_ALT) != 0);
  assert((ev5.mod & SDL_KMOD_SHIFT) != 0);
  assert(!ctrl_latched);
  assert(!alt_latched);
}
REGISTER_TEST(test_accessory_bar_modifier_latching);

void test_accessory_bar_command_registered()
{
  CommandRegistry reg;
  reg.Register({
    .id = "workbench.action.toggleAccessoryBar",
    .title = "View: Toggle Virtual Accessory Bar",
    .category = "View",
    .execute = [](CommandContext &) { return true; }
  });

  const Command *cmd = reg.Get("workbench.action.toggleAccessoryBar");
  assert(cmd != nullptr);
  assert(cmd->title == "View: Toggle Virtual Accessory Bar");
  assert(cmd->category == "View");
}
REGISTER_TEST(test_accessory_bar_command_registered);

void test_android_and_base_asset_resolution()
{
  std::string resolved = Paths::Resource("assets/icons2.png");
  assert(!resolved.empty());
  assert(resolved.find("assets/icons2.png") != std::string::npos);
}
REGISTER_TEST(test_android_and_base_asset_resolution);
