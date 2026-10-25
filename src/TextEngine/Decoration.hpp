#pragma once

#include "Basics/Types.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <cstdint>

enum class DecorationKind : uint8_t {
  LINE_BACKGROUND = 1, // Full-line background tint
  GUTTER_ICON     = 2, // Icon/glyph in gutter next to line number
  EOL_TEXT        = 3, // Virtual text rendered at the end of the line
  INLAY_HINT      = 4, // Inline badge at line, column
};

struct Decoration {
  int line = 0;              // 0-based line index
  int column = 0;            // 0-based column index (for INLAY_HINT)
  DecorationKind kind = DecorationKind::LINE_BACKGROUND;
  std::string text;          // Text for gutter icon, EOL text, or inlay hint
  uint32_t color = 0;        // RGBA color (0 = default based on theme/kind)
  uint32_t background = 0;   // RGBA background color (e.g. for inlay hint badge or line tint)
};

// Helper to parse hex strings like "#RRGGBB", "#RRGGBBAA", "#RGB", "0x...", or return fallback.
static inline uint32_t ParseDecorationColor(std::string_view text, uint32_t fallback = 0)
{
  if (text.empty()) return fallback;
  if (text[0] == '#') text.remove_prefix(1);
  else if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) text.remove_prefix(2);

  auto hex_val = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };

  if (text.size() == 3) { // #RGB -> #RRGGBBFF
    int r = hex_val(text[0]);
    int g = hex_val(text[1]);
    int b = hex_val(text[2]);
    if (r < 0 || g < 0 || b < 0) return fallback;
    uint32_t rr = (uint32_t)(r * 17);
    uint32_t gg = (uint32_t)(g * 17);
    uint32_t bb = (uint32_t)(b * 17);
    return (rr << 24) | (gg << 16) | (bb << 8) | 0xFF;
  }

  if (text.size() == 6) { // RRGGBB -> RRGGBBFF
    uint32_t n = 0;
    for (char ch : text) {
      int d = hex_val(ch);
      if (d < 0) return fallback;
      n = (n << 4) | (uint32_t)d;
    }
    return (n << 8) | 0xFF;
  }

  if (text.size() == 8) { // RRGGBBAA
    uint32_t n = 0;
    for (char ch : text) {
      int d = hex_val(ch);
      if (d < 0) return fallback;
      n = (n << 4) | (uint32_t)d;
    }
    return n;
  }

  return fallback;
}
