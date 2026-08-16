#include "TermColor.hpp"
#include "Doctor/Doctor.hpp"


auto TermColor::FromColorCode(int cc) -> TermColor
{
  bool is_bright = false;
  bool is_background = false;
  Kind kind;

  switch (cc / 10) {
  case 3: break; 
  case 4: is_background = true; break;
  case 9: is_bright = true; break; 
  case 10: is_bright = true; is_background = true; break; 
  default: return {};
  }

  /* same order */
  kind = Kind(cc%10+1);
  if (int(kind) > 8) {
    Doctor::LogWarning("Invalid term color: %d\n", cc);
    return {};
  }

  return {
    .is_background = is_background,
    .is_bright = is_bright,
    .kind = kind,
  };
}

auto TermColor::FromRgb(U8 r, U8 g, U8 b, bool is_bg) -> TermColor
{
  Rgba packed_rgba = ((U32)r << 24) | ((U32)g << 16) | ((U32)b << 8) | 0xFF;
  return {
    .is_background = is_bg,
    .is_bright = false,
    .kind = Kind::RGB,
    .rgb = packed_rgba,
  };
}

auto TermColor::From256(int index, bool is_bg) -> TermColor
{
  if (index < 0 || index > 255) {
    return {};
  }

  // 0-7: standard colors
  if (index < 8) {
    return {
      .is_background = is_bg,
      .is_bright = false,
      .kind = Kind(index + 1),
    };
  }

  // 8-15: high intensity colors
  if (index < 16) {
    return {
      .is_background = is_bg,
      .is_bright = true,
      .kind = Kind(index - 8 + 1),
    };
  }

  // 16-231: 6x6x6 color cube
  if (index < 232) {
    int idx = index - 16;
    int b = idx % 6;
    int g = (idx / 6) % 6;
    int r = idx / 36;
    auto val = [](int v) -> U8 { return v == 0 ? 0 : (U8)(55 + v * 40); };
    return FromRgb(val(r), val(g), val(b), is_bg);
  }

  // 232-255: grayscale ramp from 232 (dark) to 255 (light)
  U8 gray = (U8)(8 + (index - 232) * 10);
  return FromRgb(gray, gray, gray, is_bg);
}
