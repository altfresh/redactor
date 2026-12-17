#include "Paths.hpp"
#include <SDL3/SDL_filesystem.h>
#include <cstdlib>
#include <filesystem>
#include <vector>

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
#if defined(__EMSCRIPTEN__)
    // The files are preloaded at the root of the virtual filesystem. Absolute,
    // so they stay the browser's own when the open folder is a server's
    // (relative paths are then the server's, see RemoteVfs).
    return "/";
#elif defined(__ANDROID__)
    return "";  // files are bundled in the APK's assets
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

auto FindBundledTool(std::string_view name, std::string_view exe_dir, std::string_view resource_root) -> std::string
{
  std::vector<fs::path> dirs;
  if (!exe_dir.empty()) {
    fs::path dir(exe_dir);
    if (!dir.has_filename()) dir = dir.parent_path();  // SDL_GetBasePath ends with a separator
    dirs.push_back(dir);
    dirs.push_back(dir.parent_path());
  }
  if (!resource_root.empty()) dirs.push_back(fs::path(resource_root));

  std::error_code ec;
  for (const fs::path &dir : dirs) {
    for (const char *suffix : {"", ".exe"}) {
      fs::path candidate = dir / (std::string(name) + suffix);
      if (fs::is_regular_file(candidate, ec)) return candidate.string();
    }
  }
  return "";
}

auto BundledTool(std::string_view name) -> std::string
{
#if defined(__EMSCRIPTEN__) || defined(__ANDROID__)
  return "";
#else
  const char *base = SDL_GetBasePath();
  return FindBundledTool(name, base ? base : "", ResourceRoot());
#endif
}

auto DefaultConfigFile() -> std::string
{
  return Resource("redactor.toml");
}

static auto _Env(const char *name) -> std::string
{
  const char *value = std::getenv(name);
  return value ? value : "";
}

auto UserConfigFile() -> std::string
{
  fs::path dir;
#if defined(__EMSCRIPTEN__)
  dir = "/config";
#elif defined(_WIN32)
  std::string appdata = _Env("APPDATA");
  if (appdata.empty()) return "";
  dir = fs::path(appdata) / "Redactor";
#elif defined(__APPLE__)
  std::string home = _Env("HOME");
  if (home.empty()) return "";
  dir = fs::path(home) / "Library" / "Application Support" / "Redactor";
#else
  std::string config_home = _Env("XDG_CONFIG_HOME");
  if (config_home.empty()) {
    std::string home = _Env("HOME");
    if (home.empty()) return "";
    config_home = home + "/.config";
  }
  dir = fs::path(config_home) / "redactor";
#endif
  return (dir / "redactor.toml").string();
}

auto UserStateFile(std::string_view name) -> std::string
{
  std::string config = UserConfigFile();
  if (config.empty()) return "";
  return (fs::path(config).parent_path() / name).string();
}

}
