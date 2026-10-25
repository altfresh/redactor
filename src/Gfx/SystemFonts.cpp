#include "SystemFonts.hpp"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace {

struct _FontFile
{
  std::ifstream in;

  auto Read(uint64_t offset, size_t size) -> std::string
  {
    std::string bytes(size, '\0');
    in.clear();
    in.seekg((std::streamoff)offset);
    in.read(bytes.data(), (std::streamsize)size);
    if ((size_t)in.gcount() != size) return "";
    return bytes;
  }
};

auto _U16(const std::string &b, size_t at) -> uint32_t
{
  if (at + 2 > b.size()) return 0;
  return ((uint8_t)b[at] << 8) | (uint8_t)b[at + 1];
}

auto _U32(const std::string &b, size_t at) -> uint32_t
{
  if (at + 4 > b.size()) return 0;
  return ((uint32_t)_U16(b, at) << 16) | _U16(b, at + 2);
}

auto _Utf16BeToUtf8(const std::string &b) -> std::string
{
  std::string out;
  for (size_t i = 0; i + 1 < b.size(); i += 2) {
    uint32_t c = _U16(b, i);
    if (c >= 0xD800 && c < 0xDC00 && i + 3 < b.size()) {
      uint32_t low = _U16(b, i + 2);
      if (low >= 0xDC00 && low < 0xE000) {
        c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
        i += 2;
      }
    }
    if (c < 0x80) {
      out += (char)c;
    } else if (c < 0x800) {
      out += (char)(0xC0 | (c >> 6));
      out += (char)(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += (char)(0xE0 | (c >> 12));
      out += (char)(0x80 | ((c >> 6) & 0x3F));
      out += (char)(0x80 | (c & 0x3F));
    } else {
      out += (char)(0xF0 | (c >> 18));
      out += (char)(0x80 | ((c >> 12) & 0x3F));
      out += (char)(0x80 | ((c >> 6) & 0x3F));
      out += (char)(0x80 | (c & 0x3F));
    }
  }
  return out;
}

// One name from the 'name' table (1 family, 2 style; 16 and 17 their
// "typographic" versions, for families of more than four styles). The
// Windows English one when there is one: it's what font pickers show.
auto _Name(const std::string &table, uint32_t name_id) -> std::string
{
  uint32_t count = _U16(table, 2);
  uint32_t strings = _U16(table, 4);
  int best_score = 0;
  std::string best;
  for (uint32_t i = 0; i < count; i++) {
    size_t rec = 6 + i * 12;
    if (_U16(table, rec + 6) != name_id) continue;
    uint32_t platform = _U16(table, rec), encoding = _U16(table, rec + 2), language = _U16(table, rec + 4);
    uint32_t length = _U16(table, rec + 8), offset = _U16(table, rec + 10);
    if (strings + offset + length > table.size()) continue;
    std::string raw = table.substr(strings + offset, length);

    int score = 0;
    std::string text;
    if (platform == 3 && (encoding == 1 || encoding == 10)) {
      score = language == 0x409 ? 4 : 3;
      text = _Utf16BeToUtf8(raw);
    } else if (platform == 0) {
      score = 2;
      text = _Utf16BeToUtf8(raw);
    } else if (platform == 1 && encoding == 0) {
      score = 1;
      for (char c : raw) text += (uint8_t)c < 0x80 ? c : '?';
    }
    if (score > best_score && !text.empty()) {
      best_score = score;
      best = text;
    }
  }
  return best;
}

auto _FaceLower(std::string_view text) -> std::string
{
  std::string out(text);
  for (char &c : out) c = (char)std::tolower((unsigned char)c);
  return out;
}

} // namespace

auto ReadFontFace(const std::string &path) -> std::optional<FontFace>
{
  _FontFile file{std::ifstream(path, std::ios::binary)};
  if (!file.in) return std::nullopt;

  uint64_t font_offset = 0;
  std::string header = file.Read(0, 12);
  if (header.size() < 12) return std::nullopt;
  if (header.compare(0, 4, "ttcf") == 0) {
    // A collection (tag, version, font count, then each font's offset): its
    // first font, which is what TTF_OpenFont opens.
    font_offset = _U32(file.Read(12, 4), 0);
    header = file.Read(font_offset, 12);
    if (header.size() < 12) return std::nullopt;
  }
  uint32_t version = _U32(header, 0);
  if (version != 0x00010000 && header.compare(0, 4, "OTTO") != 0 && header.compare(0, 4, "true") != 0) {
    return std::nullopt;
  }

  uint32_t table_count = _U16(header, 4);
  std::string directory = file.Read(font_offset + 12, (size_t)table_count * 16);
  std::string name_table, post_table, os2_table;
  bool outlines = false;
  for (uint32_t i = 0; i < table_count; i++) {
    size_t entry = (size_t)i * 16;
    std::string tag = directory.substr(entry, 4);
    uint32_t offset = _U32(directory, entry + 8), length = _U32(directory, entry + 12);
    if (tag == "name" && length < (1 << 20)) name_table = file.Read(offset, length);
    if (tag == "post") post_table = file.Read(offset, std::min<uint32_t>(length, 16));
    if (tag == "OS/2") os2_table = file.Read(offset, std::min<uint32_t>(length, 42));
    if (tag == "glyf" || tag == "CFF " || tag == "CFF2") outlines = true;
  }
  // Without outlines it's bitmaps only (color emoji): SDL_ttf can't draw
  // text in it at any size.
  if (name_table.empty() || !outlines) return std::nullopt;

  FontFace face;
  face.path = path;
  face.family = _Name(name_table, 16);
  if (face.family.empty()) face.family = _Name(name_table, 1);
  face.style = _Name(name_table, 17);
  if (face.style.empty()) face.style = _Name(name_table, 2);
  if (face.family.empty()) return std::nullopt;
  if (face.style.empty()) face.style = "Regular";
  // Monospaced: as the 'post' table says (what SDL_ttf goes by), or its
  // PANOSE classification (Latin text, proportion monospaced), or its name:
  // variable and CJK monospaced fonts often say so only there.
  bool fixed_pitch = _U32(post_table, 12) != 0;
  bool panose_mono = os2_table.size() >= 42 && os2_table[32] == 2 && os2_table[35] == 9;
  std::string family = " " + _FaceLower(face.family) + " ";
  bool named_mono = family.find(" mono ") != std::string::npos;
  face.monospace = fixed_pitch || panose_mono || named_mono;
  return face;
}

auto GroupFontFamilies(const std::vector<FontFace> &faces) -> std::vector<FontFamily>
{
  // How regular a style is: lower is more, -1 not upright at all.
  auto regularity = [](const std::string &style) {
    std::string s = _FaceLower(style);
    if (s.find("italic") != std::string::npos || s.find("oblique") != std::string::npos) return -1;
    static const char *const ORDER[] = {"regular", "book", "normal", "roman", "medium"};
    for (int i = 0; i < (int)std::size(ORDER); i++) {
      if (s == ORDER[i]) return i;
    }
    return 100;
  };

  std::vector<FontFamily> families;
  std::vector<int> best_regularity;
  for (const FontFace &face : faces) {
    auto it = std::find_if(families.begin(), families.end(),
                           [&](const FontFamily &family) { return family.name == face.family; });
    if (it == families.end()) {
      families.push_back({.name = face.family});
      best_regularity.push_back(-1);
      it = families.end() - 1;
    }
    size_t index = it - families.begin();

    std::string style = _FaceLower(face.style);
    int r = regularity(face.style);
    if (r >= 0 && (best_regularity[index] < 0 || r < best_regularity[index])) {
      it->regular = face.path;
      it->monospace = face.monospace;
      best_regularity[index] = r;
    }
    if (style == "bold" && it->bold.empty()) it->bold = face.path;
    if ((style == "italic" || style == "oblique") && it->italic.empty()) it->italic = face.path;
  }

  std::erase_if(families, [](const FontFamily &family) { return family.regular.empty(); });
  std::sort(families.begin(), families.end(), [](const FontFamily &a, const FontFamily &b) {
    return _FaceLower(a.name) < _FaceLower(b.name);
  });
  return families;
}

auto ScanFontFamilies(const std::vector<std::string> &dirs) -> std::vector<FontFamily>
{
  std::vector<FontFace> faces;
  for (const std::string &dir : dirs) {
    std::error_code ec;
    auto options = std::filesystem::directory_options::skip_permission_denied;
    for (auto it = std::filesystem::recursive_directory_iterator(dir, options, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
      if (!it->is_regular_file(ec)) continue;
      std::string ext = _FaceLower(it->path().extension().string());
      if (ext != ".ttf" && ext != ".otf" && ext != ".ttc") continue;
      if (auto face = ReadFontFace(it->path().string())) faces.push_back(*face);
    }
  }
  return GroupFontFamilies(faces);
}
