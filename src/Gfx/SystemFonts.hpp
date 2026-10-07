#pragma once

// The fonts installed on the system, by family, for choosing the UI and code
// fonts. Names come straight from each file's tables, not through FreeType,
// so a scan can run off the main thread while the UI draws.

#include <optional>
#include <string>
#include <vector>

struct FontFace
{
  std::string path = {};
  std::string family = {}; // "Adwaita Sans"
  std::string style = {};  // "Regular", "Bold Italic"
  bool monospace = false;
};

struct FontFamily
{
  std::string name = {};
  bool monospace = false;
  std::string regular = {}; // the file of each face; bold and italic may be empty
  std::string bold = {};
  std::string italic = {};
};

// The family and style of a .ttf/.otf file, or of the first font in a .ttc;
// none when it isn't a font file this can read.
auto ReadFontFace(const std::string &path) -> std::optional<FontFace>;

// The faces as families, sorted by name. A family needs a regular face (or
// another upright one) to be listed; one listed twice (installed for the user
// and system-wide) keeps the first.
auto GroupFontFamilies(const std::vector<FontFace> &faces) -> std::vector<FontFamily>;

// Every font file under `dirs` (see SystemFontDirs), as families. Reads every
// file's header: slow enough to do on a worker thread.
auto ScanFontFamilies(const std::vector<std::string> &dirs) -> std::vector<FontFamily>;
