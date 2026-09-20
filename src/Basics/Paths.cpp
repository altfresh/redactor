#include "Paths.hpp"
#include <SDL3/SDL_filesystem.h>
#include <filesystem>

namespace Paths
{

namespace fs = std::filesystem;

// A file every install ships and startup needs, so it identifies a real
// resource root rather than any folder that happens to contain "assets".
static bool HasMarker(const fs::path &dir)
{
  std::error_code ec;
  return fs::is_regular_file(dir / "assets" / "icons2.png", ec);
}

auto FindResourceRoot(std::string_view cwd, std::string_view exe_dir) -> std::string
{
  if (!cwd.empty() && HasMarker(fs::path(cwd))) return "";

  if (!exe_dir.empty()) {
    // SDL_GetBasePath ends with a separator; drop it so parent_path() below
    // means "the directory above", not "the same directory".
    fs::path dir(exe_dir);
    if (!dir.has_filename()) dir = dir.parent_path();

    if (HasMarker(dir)) return dir.string();
    if (HasMarker(dir.parent_path())) return dir.parent_path().string();
  }
  return "";
}

auto ResourceRoot() -> const std::string &
{
  static const std::string root = []() -> std::string {
#ifdef __EMSCRIPTEN__
    return "";  // files are preloaded into the virtual filesystem's root
#else
    std::error_code ec;
    std::string cwd = fs::current_path(ec).string();
    const char *base = SDL_GetBasePath();
    return FindResourceRoot(ec ? "" : cwd, base ? base : "");
#endif
  }();
  return root;
}

auto Resource(std::string_view rel) -> std::string
{
  const std::string &root = ResourceRoot();
  if (root.empty() || rel.empty() || fs::path(rel).is_absolute()) return std::string(rel);
  return (fs::path(root) / rel).string();
}

auto ConfigFile() -> std::string
{
  return Resource("redactor.toml");
}

}
