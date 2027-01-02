#include "UI/Theme.hpp"
#include <algorithm>
#include <iterator>

static UiTheme _current_theme = UiTheme::DARK;

void SetUiTheme(UiTheme theme)
{
  _current_theme = theme;
}

auto GetUiTheme() -> UiTheme
{
  return _current_theme;
}

static bool _reduce_motion = false;
void SetReduceMotion(bool on) { _reduce_motion = on; }
bool ReduceMotion() { return _reduce_motion; }

// A gray's lightness in the dark theme -> in the light one. Backgrounds
// (darkest) become the lightest, text (lightest) the darkest, with the
// steps between them kept apart enough to tell a panel from its border.
struct _ThRampPoint { int dark, light; };
static const _ThRampPoint _TH_RAMP[] = {
  {0x00, 0xFF}, {0x11, 0xFA}, {0x1E, 0xF7}, {0x22, 0xF5}, {0x26, 0xF0},
  {0x2A, 0xEC}, {0x33, 0xE6}, {0x3A, 0xDE}, {0x44, 0xD2}, {0x55, 0xBE},
  {0x66, 0xA6}, {0x77, 0x8C}, {0x88, 0x77}, {0x99, 0x66}, {0xAA, 0x58},
  {0xBB, 0x48}, {0xCC, 0x38}, {0xDD, 0x2C}, {0xEE, 0x22}, {0xFF, 0x1A},
};

static auto _ThRamp(int lightness) -> int
{
  for (size_t i = 1; i < std::size(_TH_RAMP); i++) {
    const _ThRampPoint &a = _TH_RAMP[i - 1], &b = _TH_RAMP[i];
    if (lightness <= b.dark) {
      return a.light + (lightness - a.dark) * (b.light - a.light) / (b.dark - a.dark);
    }
  }
  return _TH_RAMP[std::size(_TH_RAMP) - 1].light;
}

// The accents the UI uses for text and icons, and a darker version of each
// that reads on a light background.
struct _ThAccent { Rgba dark, light; };
static const _ThAccent _TH_ACCENTS[] = {
  {0x7AA2F7, 0x2F5FC4}, // link blue
  {0x88CCFF, 0x1F6FB2},
  {0x9ECE6A, 0x3D7A1F}, // green
  {0x88FF88, 0x1E8A1E},
  {0xE0AF68, 0x9A6000}, // orange
  {0xE6C07B, 0x8A6400},
  {0xFFAA44, 0xB35C00},
  {0xFFA500, 0xB36B00},
  {0xFFCC66, 0x9A6A00},
  {0xFFFF77, 0x857400},
  {0xF7768E, 0xC42B4A}, // red
  {0xFF6666, 0xC42222},
  {0xFF7777, 0xC03030},
  {0xFF8888, 0xC03535},
  {0xE5534B, 0xC4362E},
  {0xBB9AF7, 0x6E44C2}, // purple
  {0xFF77FF, 0x990099},
};

// A color on the green phosphor screen of the hacker theme.
static auto _ThHacker(Rgba dark) -> Rgba
{
  int r = (dark >> 24) & 0xFF, g = (dark >> 16) & 0xFF, b = (dark >> 8) & 0xFF;
  int lightness = (r * 299 + g * 587 + b * 114) / 1000;
  // Errors and warnings keep their red or orange.
  if (r - b > 0x50 && r - g > 0x28) return dark;
  // Panels (dark) sink towards black, text (light) is a full green with a
  // little white in it, the more the lighter it was.
  int green = lightness < 0x60 ? lightness * 3 / 4 : 0x48 + (lightness - 0x60) * (0xFF - 0x48) / (0xFF - 0x60);
  int rest = lightness < 0x60 ? lightness / 4 : 0x18 + (lightness - 0x60) * (0x99 - 0x18) / (0xFF - 0x60);
  return ((Rgba)rest << 24) | ((Rgba)green << 16) | ((Rgba)rest << 8) | (dark & 0xFF);
}

auto Th(Rgba dark) -> Rgba
{
  if (_current_theme == UiTheme::DARK) return dark;
  if (_current_theme == UiTheme::HACKER) return _ThHacker(dark);

  Rgba rgb = dark >> 8;
  Rgba alpha = dark & 0xFF;
  // A see-through black darkens what's under it (a code block, a dimmed
  // backdrop): it does on light too, where less of it is as visible.
  if (rgb == 0 && alpha < 0xFF) return alpha / 3;
  for (const _ThAccent &accent : _TH_ACCENTS) {
    if (accent.dark == rgb) return (accent.light << 8) | alpha;
  }

  int r = (dark >> 24) & 0xFF, g = (dark >> 16) & 0xFF, b = (dark >> 8) & 0xFF;
  int hi = std::max({r, g, b}), lo = std::min({r, g, b});
  int lightness = (r * 299 + g * 587 + b * 114) / 1000;

  int target = _ThRamp(lightness);
  auto pack = [&](int nr, int ng, int nb) {
    auto c = [](int v) { return (Rgba)std::clamp(v, 0, 0xFF); };
    return (c(nr) << 24) | (c(ng) << 16) | (c(nb) << 8) | alpha;
  };
  if (hi - lo <= 0x30 || lightness < 0x60) {
    // A gray, a gray with a tint (a bluish panel), or any dark color (a
    // background in the dark theme: a dark blue selected row): move it
    // along the ramp, keeping the tint.
    int shift = target - lightness;
    return pack(r + shift, g + shift, b + shift);
  }
  if (lightness > 0x90 && alpha >= 0x80) {
    // A light accent not in the table: scaled down to the lightness the
    // ramp gives it, keeping its hue. Faint tints of it (alpha) stay: they
    // work on both.
    return pack(r * target / lightness, g * target / lightness, b * target / lightness);
  }
  return dark;
}
