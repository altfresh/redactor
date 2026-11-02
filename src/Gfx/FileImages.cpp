#include "FileImages.hpp"
#include "ResourcePack.hpp"
#include "Basics/Fnv64.hpp"
#include "SDL3/SDL_timer.h"
#include <cstdio>

auto FileImages::Get(ResourcePack &res, const std::string &path) -> const Entry *
{
  if (!res.renderer || path.empty()) return nullptr;
  U64 now = SDL_GetTicks();
  if (this->entries.size() >= MAX_ENTRIES && !this->entries.count(path)) this->Clear(res);
  auto [it, added] = this->entries.try_emplace(path);
  Entry &entry = it->second;
  if (!added && now - entry.checked_ms < this->recheck_ms) return entry.res_id.empty() ? nullptr : &entry;
  entry.checked_ms = now;

  std::error_code ec;
  bool exists = std::filesystem::is_regular_file(path, ec) && !ec;
  std::filesystem::file_time_type mtime{};
  uintmax_t size = 0;
  if (exists) {
    mtime = std::filesystem::last_write_time(path, ec);
    if (!ec) size = std::filesystem::file_size(path, ec);
    if (ec) exists = false;
  }
  if (!added && exists == entry.exists && mtime == entry.mtime && size == entry.size) {
    return entry.res_id.empty() ? nullptr : &entry;
  }

  // New, or its file changed: (re)load it.
  if (!entry.res_id.empty()) res.RemoveTexture(entry.res_id);
  entry.res_id.clear();
  entry.w = entry.h = 0;
  entry.exists = exists;
  entry.mtime = mtime;
  entry.size = size;
  if (exists && size > 0 && size <= MAX_BYTES) {
    if (SDL_Texture *texture = res.LoadTexture(path)) {
      float w = 0, h = 0;
      SDL_GetTextureSize(texture, &w, &h);
      char id[64];
      snprintf(id, sizeof id, "md.img.%016llx.%llu",
               (unsigned long long)Fnv64::HashStr(Fnv64::HashInit(), path), (unsigned long long)++this->loads);
      entry.res_id = id;
      entry.w = w;
      entry.h = h;
      res.AddTexture(entry.res_id, texture);
    }
  }
  if (!added) this->generation++;
  return entry.res_id.empty() ? nullptr : &entry;
}

auto FileImages::Clear(ResourcePack &res) -> void
{
  for (auto &[path, entry] : this->entries) {
    if (!entry.res_id.empty()) res.RemoveTexture(entry.res_id);
  }
  if (!this->entries.empty()) this->generation++;
  this->entries.clear();
}

static auto _PercentDecode(std::string_view text) -> std::string
{
  auto hex = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::string out;
  for (size_t i = 0; i < text.size(); i++) {
    if (text[i] == '%' && i + 2 < text.size() && hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0) {
      out += (char)(hex(text[i + 1]) * 16 + hex(text[i + 2]));
      i += 2;
    } else {
      out += text[i];
    }
  }
  return out;
}

auto ResolveImagePath(std::string_view base, std::string_view src) -> std::string
{
  if (src.empty() || src[0] == '#') return "";
  // A "?query" or "#fragment" isn't part of the file's name.
  size_t cut = src.find_first_of("?#");
  if (cut != std::string_view::npos) src = src.substr(0, cut);

  if (src.substr(0, 7) == "file://") {
    std::string path = _PercentDecode(src.substr(7));
    if (path.size() > 2 && path[0] == '/' && path[2] == ':') path.erase(0, 1); // /C:/... -> C:/...
    return path;
  }
  // Any other scheme ("https:", "data:") isn't a file. A drive letter (C:)
  // is one character before its colon, a scheme more.
  size_t colon = src.find(':'), slash = src.find_first_of("/\\");
  if (colon != std::string_view::npos && colon > 1 && (slash == std::string_view::npos || colon < slash)) return "";
  if (src.substr(0, 2) == "//") return ""; // a URL without its scheme

  std::filesystem::path path(_PercentDecode(src));
  if (path.is_absolute()) return path.lexically_normal().string();
  if (base.empty()) return "";
  return (std::filesystem::path(base) / path).lexically_normal().string();
}
