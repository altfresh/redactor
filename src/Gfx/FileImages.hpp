#pragma once

// Images from files on disk, for markdown that shows them: each is loaded the
// first time it's asked for and held as a texture in a ResourcePack (under an
// id of its own), then looked at again now and then, so an edited image shows
// its new pixels.

#include "Basics/Types.hpp"
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>

struct ResourcePack;

struct FileImages
{
  struct Entry
  {
    std::string res_id; // the texture's id in the pack; empty: not shown (missing, not an image, too large)
    F32 w = 0, h = 0;   // pixels
    bool exists = false;
    std::filesystem::file_time_type mtime{};
    uintmax_t size = 0;
    U64 checked_ms = 0;
  };
  std::unordered_map<std::string, Entry> entries;
  // Bumped when an image asked for before changes (its file was edited,
  // appeared or went away), or the entries are dropped: layouts made with the
  // old sizes are stale.
  U64 generation = 0;
  // Numbers each load: a texture's id has its own, so the screen cache (which
  // knows an image by its id) redraws an edited image of the same size.
  U64 loads = 0;
  // How often (ms) a file is looked at again for changes.
  U64 recheck_ms = 1000;
  static constexpr uintmax_t MAX_BYTES = 64u << 20; // larger files aren't read
  static constexpr size_t MAX_ENTRIES = 64;         // more, and all are dropped

  // The image at `path` (absolute), loaded if it's new, and looked at again
  // for changes once recheck_ms has passed. Null if it can't be shown.
  auto Get(ResourcePack &res, const std::string &path) -> const Entry *;
  // Frees every texture.
  auto Clear(ResourcePack &res) -> void;
};

// Where a markdown image's `src` is on disk: an absolute path, a file:// URL,
// or a path relative to `base` (a folder), percent-escapes read. Empty for
// other URLs (https:, data:), a "#fragment", and a relative path with no base.
auto ResolveImagePath(std::string_view base, std::string_view src) -> std::string;
