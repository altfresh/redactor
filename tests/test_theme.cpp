#include "test_common.hpp"
#include "UI/Theme.hpp"
#include <cassert>

static int _Lightness(Rgba c)
{
  int r = (c >> 24) & 0xFF, g = (c >> 16) & 0xFF, b = (c >> 8) & 0xFF;
  return (r * 299 + g * 587 + b * 114) / 1000;
}

void test_theme_dark_is_identity()
{
  SetUiTheme(UiTheme::DARK);
  for (Rgba c : {0x1E1E1EFFu, 0x7AA2F7FFu, 0x00000080u, 0x4CAF50FFu}) assert(Th(c) == c);
}

void test_theme_light_inverts_grays_in_order()
{
  SetUiTheme(UiTheme::LIGHT);
  // Ramp points land exactly, and keep their alpha.
  assert(Th(0x1E1E1EFF) == 0xF7F7F7FF);
  assert(Th(0xFFFFFF80) == 0x1A1A1A80);
  // Darker in the dark theme is lighter in the light one, all the way along,
  // so a panel stays apart from its border.
  int last = 0x100;
  for (int v = 0; v <= 0xFF; v++) {
    int light = _Lightness(Th(((Rgba)v << 24) | ((Rgba)v << 16) | ((Rgba)v << 8) | 0xFF));
    assert(light <= last);
    last = light;
  }
  assert(_Lightness(Th(0x000000FF)) - _Lightness(Th(0xFFFFFFFF)) > 0xC0);
  // A tinted panel keeps its tint.
  Rgba panel = Th(0x1A1B26FF);
  assert((panel >> 8 & 0xFF) > (panel >> 24 & 0xFF)); // still bluish
  assert(_Lightness(panel) > 0xE0);
  SetUiTheme(UiTheme::DARK);
}

void test_theme_light_accents_and_overlays()
{
  SetUiTheme(UiTheme::LIGHT);
  // Known accents use their tuned darker pair, keeping alpha.
  assert(Th(0x7AA2F780) == 0x2F5FC480);
  // A see-through black still darkens, but less.
  assert(Th(0x00000080) == 0x0000002A);
  // A saturated mid fill (a green button) stays as it is.
  assert(Th(0x4CAF50FF) == 0x4CAF50FF);
  // A light accent not in the table gets darker, keeping its hue...
  Rgba pink = Th(0xFFB0B0FF);
  int r = pink >> 24 & 0xFF, g = pink >> 16 & 0xFF, b = pink >> 8 & 0xFF;
  assert(r > g && g == b && _Lightness(pink) < 0x60 && (pink & 0xFF) == 0xFF);
  // ...but a faint tint of it works on both and stays.
  assert(Th(0xFFB0B040) == 0xFFB0B040);
  SetUiTheme(UiTheme::DARK);
}

REGISTER_TEST(test_theme_dark_is_identity);
REGISTER_TEST(test_theme_light_inverts_grays_in_order);
REGISTER_TEST(test_theme_light_accents_and_overlays);
