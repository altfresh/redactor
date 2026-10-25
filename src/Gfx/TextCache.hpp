#pragma once

#include "Basics/Types.hpp"
#include <SDL3_ttf/SDL_ttf.h>

#include <string>
#include <string_view>
#include <unordered_map>

// What SDL_ttf made from a string in a font (its width, a TTF_Text), kept
// across frames. SDL_ttf remembers only the last 8 strings it shaped, and a
// frame measures and draws hundreds, so without this every string is shaped
// again (harfbuzz, a dozen allocations) each time it's measured or drawn.
//
// An entry is for one font at one generation: SDL_ttf gives a font a new,
// never reused generation when it's opened or resized, so a resized or
// reopened font misses rather than finding the old size's results. Changes
// that keep the generation (direction, script, fallbacks) need a Clear().
// Entries not used for a couple of seconds go.
template <typename V>
struct TextCache
{
  struct Entry
  {
    TTF_Font *font = nullptr;
    Uint32 generation = 0;
    std::string text;
    U64 last_used = 0;
    V value{};
  };

  std::unordered_map<U64, Entry> entries;
  U64 frame = 0;

  // The value for `text` in `font`; `make()` makes it on a miss.
  template <typename Make>
  V &Get(TTF_Font *font, std::string_view text, Make make)
  {
    Uint32 generation = TTF_GetFontGeneration(font);
    U64 key = std::hash<std::string_view>{}(text);
    key ^= ((U64)(uintptr_t)font + ((U64)generation << 32)) * 0x9E3779B97F4A7C15ull;
    Entry &entry = this->entries[key];
    if (entry.font != font || entry.generation != generation || entry.text != text) {
      // New, or a hash collision: the newest string takes the slot.
      entry.font = font;
      entry.generation = generation;
      entry.text.assign(text);
      entry.value = make();
    }
    entry.last_used = this->frame;
    return entry.value;
  }

  // Once a frame: drops what hasn't been used for 120 frames, checking every 60.
  void EndFrame()
  {
    this->frame++;
    if (this->frame % 60 != 0) return;
    std::erase_if(this->entries, [&](const auto &it) { return this->frame - it.second.last_used > 120; });
  }

  void Clear() { this->entries.clear(); }
};
