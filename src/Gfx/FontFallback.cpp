#include "FontFallback.hpp"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace {

// Each a kind of coverage; the first of its files that is installed is used.
struct FallbackGroup
{
  bool monospace_only;
  std::vector<const char *> files;
};

// Fonts drawn only by FreeType's outline rasterizer: SDL_ttf can't scale a
// bitmap-only font (Noto Color Emoji, Apple Color Emoji), so emoji come from
// monochrome emoji fonts.
const FallbackGroup GROUPS[] = {
  // Latin, Greek, Cyrillic, box drawing, arrows and common symbols, in the
  // code font's width.
  {true, {"DejaVuSansMono.ttf", "NotoSansMono-Regular.ttf", "NotoSansMono[wght].ttf",
          "NotoSansMono[wdth,wght].ttf", "LiberationMono-Regular.ttf", "consola.ttf", "Menlo.ttc"}},
  {false, {"DejaVuSans.ttf", "NotoSans-Regular.ttf", "NotoSans[wght].ttf", "NotoSans[wdth,wght].ttf",
           "LiberationSans-Regular.ttf", "segoeui.ttf", "Arial Unicode.ttf"}},
  // Dingbats (✓ ✗ ★), more arrows, shapes.
  {false, {"NotoSansSymbols2-Regular.ttf", "seguisym.ttf", "Apple Symbols.ttf", "Symbola.ttf", "Symbola.otf"}},
  {false, {"NotoSansSymbols-Regular.ttf", "NotoSansSymbols[wght].ttf"}},
  {false, {"NotoSansMath-Regular.ttf", "STIXTwoMath-Regular.otf", "cambria.ttc"}},
  // Chinese, Japanese, Korean: the monospaced cut for code first.
  {true, {"NotoSansMonoCJK-VF.ttc", "NotoSansMonoCJK-Regular.ttc", "NotoSansMonoCJKsc-Regular.otf"}},
  {false, {"NotoSansCJK-VF.ttc", "NotoSansCJK-Regular.ttc", "NotoSansCJKsc-Regular.otf", "NotoSansCJKjp-Regular.otf",
           "msyh.ttc", "PingFang.ttc", "Hiragino Sans GB.ttc", "DroidSansFallbackFull.ttf", "DroidSansFallback.ttf",
           "wqy-microhei.ttc", "wqy-zenhei.ttc"}},
  {false, {"NotoEmoji-Regular.ttf", "NotoEmoji[wght].ttf", "seguiemj.ttf", "Symbola.ttf", "Symbola.otf"}},
};

auto _Lower(std::string_view text) -> std::string
{
  std::string out(text);
  for (char &c : out) c = (char)std::tolower((unsigned char)c);
  return out;
}

auto _FileName(std::string_view path) -> std::string_view
{
  size_t slash = path.find_last_of("/\\");
  return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

auto _Env(const char *name) -> std::string
{
  const char *value = std::getenv(name);
  return value ? value : "";
}

} // namespace

auto SystemFontDirs() -> std::vector<std::string>
{
  std::vector<std::string> dirs;
#if defined(__EMSCRIPTEN__)
  // No system fonts in the browser.
#elif defined(_WIN32)
  std::string windir = _Env("WINDIR");
  dirs.push_back((windir.empty() ? std::string("C:\\Windows") : windir) + "\\Fonts");
  std::string local = _Env("LOCALAPPDATA");
  if (!local.empty()) dirs.push_back(local + "\\Microsoft\\Windows\\Fonts");
#elif defined(__APPLE__)
  dirs = {"/System/Library/Fonts", "/Library/Fonts"};
  std::string home = _Env("HOME");
  if (!home.empty()) dirs.push_back(home + "/Library/Fonts");
#else
  std::string data_home = _Env("XDG_DATA_HOME");
  std::string home = _Env("HOME");
  if (data_home.empty() && !home.empty()) data_home = home + "/.local/share";
  if (!data_home.empty()) dirs.push_back(data_home + "/fonts");
  if (!home.empty()) dirs.push_back(home + "/.fonts");
  dirs.push_back("/usr/local/share/fonts");
  dirs.push_back("/usr/share/fonts");
#endif
  return dirs;
}

auto PickFallbackFonts(const std::vector<std::string> &available, bool monospace) -> std::vector<std::string>
{
  std::vector<std::string> names;
  names.reserve(available.size());
  for (const std::string &path : available) names.push_back(_Lower(_FileName(path)));

  std::vector<std::string> picked;
  for (const FallbackGroup &group : GROUPS) {
    if (group.monospace_only && !monospace) continue;
    for (const char *file : group.files) {
      std::string wanted = _Lower(file);
      auto it = std::find(names.begin(), names.end(), wanted);
      if (it == names.end()) continue;
      const std::string &path = available[it - names.begin()];
      if (std::find(picked.begin(), picked.end(), path) == picked.end()) picked.push_back(path);
      break;
    }
  }
  return picked;
}

auto SystemFallbackFonts(bool monospace) -> const std::vector<std::string> &
{
  static std::vector<std::string> available = [] {
    namespace fs = std::filesystem;
    std::vector<std::string> files;
    for (const std::string &dir : SystemFontDirs()) {
      std::error_code ec;
      fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
      for (; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) files.push_back(it->path().string());
      }
    }
    return files;
  }();
  static std::vector<std::string> sans = PickFallbackFonts(available, false);
  static std::vector<std::string> mono = PickFallbackFonts(available, true);
  return monospace ? mono : sans;
}

auto FindStyleFace(std::string_view regular_path, std::string_view style,
                   const std::function<bool(const std::string &)> &exists) -> std::string
{
  std::string_view name = _FileName(regular_path);
  std::string dir(regular_path.substr(0, regular_path.size() - name.size()));
  size_t dot = name.rfind('.');
  std::string stem(name.substr(0, dot));
  std::string ext(dot == std::string_view::npos ? "" : name.substr(dot));

  std::vector<std::string> styles = {std::string(style)};
  if (style == "Italic") styles.push_back("Oblique");
  if (style == "BoldItalic") styles.push_back("BoldOblique");

  std::vector<std::string> candidates;
  for (const std::string &s : styles) {
    size_t regular = stem.find("Regular");
    if (regular != std::string::npos) {
      candidates.push_back(stem.substr(0, regular) + s + stem.substr(regular + 7));
    } else {
      candidates.push_back(stem + "-" + s);
      candidates.push_back(stem + "-" + _Lower(s));
    }
  }
  for (const std::string &candidate : candidates) {
    std::string path = dir + candidate + ext;
    if (exists(path)) return path;
  }
  return "";
}
