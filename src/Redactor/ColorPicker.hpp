#pragma once

#include "Basics/Types.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

// The Insert Color popup's grids: hues along one row, then shades of the
// picked hue, saturation across and value down.
constexpr int COLOR_PICKER_HUES = 24;
constexpr int COLOR_PICKER_SHADE_COLS = 16;
constexpr int COLOR_PICKER_SHADE_ROWS = 10;

// A color as hue (degrees, 0 to 360), saturation and value (0 to 1).
struct HsvColor
{
  F32 h = 0;
  F32 s = 0;
  F32 v = 0;
};

static inline auto _ColorByte(F32 x) -> U32
{
  return (U32)std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f);
}

// Opaque, as 0xRRGGBBFF.
static inline auto HsvToRgba(HsvColor hsv) -> Rgba
{
  F32 h = std::fmod(std::fmod(hsv.h, 360.0f) + 360.0f, 360.0f);
  F32 c = hsv.v * hsv.s;
  F32 x = c * (1 - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1));
  F32 m = hsv.v - c;
  F32 r = 0, g = 0, b = 0;
  if (h < 60) {
    r = c; g = x;
  } else if (h < 120) {
    r = x; g = c;
  } else if (h < 180) {
    g = c; b = x;
  } else if (h < 240) {
    g = x; b = c;
  } else if (h < 300) {
    r = x; b = c;
  } else {
    r = c; b = x;
  }
  return (_ColorByte(r + m) << 24) | (_ColorByte(g + m) << 16) | (_ColorByte(b + m) << 8) | 0xFF;
}

static inline auto RgbaToHsv(Rgba color) -> HsvColor
{
  F32 r = (color >> 24) / 255.0f;
  F32 g = ((color >> 16) & 0xFF) / 255.0f;
  F32 b = ((color >> 8) & 0xFF) / 255.0f;
  F32 mx = std::max({r, g, b});
  F32 mn = std::min({r, g, b});
  F32 d = mx - mn;
  HsvColor hsv;
  hsv.v = mx;
  hsv.s = mx > 0 ? d / mx : 0;
  if (d > 0) {
    if (mx == r) hsv.h = 60.0f * std::fmod((g - b) / d, 6.0f);
    else if (mx == g) hsv.h = 60.0f * ((b - r) / d + 2);
    else hsv.h = 60.0f * ((r - g) / d + 4);
    if (hsv.h < 0) hsv.h += 360.0f;
  }
  return hsv;
}

// "#RRGGBB", uppercase.
static inline auto RgbaToHex(Rgba color) -> std::string
{
  char buf[9];
  snprintf(buf, sizeof(buf), "#%06X", (unsigned)(color >> 8));
  return buf;
}

// "#RRGGBB" or "RRGGBB" (either case), as 0xRRGGBBFF.
static inline auto ParseHexColor(std::string_view text) -> std::optional<Rgba>
{
  if (!text.empty() && text[0] == '#') text.remove_prefix(1);
  if (text.size() != 6) return std::nullopt;
  U32 n = 0;
  for (char ch : text) {
    U32 digit;
    if (ch >= '0' && ch <= '9') digit = ch - '0';
    else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
    else if (ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;
    else return std::nullopt;
    n = n * 16 + digit;
  }
  return (n << 8) | 0xFF;
}
