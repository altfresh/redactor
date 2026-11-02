#include "test_common.hpp"
#include "Gfx/FontFallback.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Gfx/SystemFonts.hpp"
#include "Redactor/Config.hpp"
#include <cassert>
#include <cmath>
#include <filesystem>
#include <set>
#include <string>

void test_font_fallback_pick()
{
  std::vector<std::string> fedora = {
    "/usr/share/fonts/google-noto-color-emoji-fonts/NotoColorEmoji.ttf",
    "/usr/share/fonts/google-noto-emoji-fonts/NotoEmoji-Regular.ttf",
    "/usr/share/fonts/google-noto-sans-cjk-vf-fonts/NotoSansCJK-VF.ttc",
    "/usr/share/fonts/google-noto-sans-mono-cjk-vf-fonts/NotoSansMonoCJK-VF.ttc",
    "/usr/share/fonts/google-noto-vf/NotoSans[wght].ttf",
    "/usr/share/fonts/google-noto-vf/NotoSansMono[wght].ttf",
    "/usr/share/fonts/google-noto/NotoSansSymbols2-Regular.ttf",
    "/usr/share/fonts/google-noto/NotoSansMath-Regular.ttf",
    "/usr/share/fonts/gdouros-symbola/Symbola.ttf",
    "/usr/share/fonts/liberation-sans-fonts/LiberationSans-Regular.ttf",
  };
  // One per kind, in order; the color (bitmap) emoji font isn't one of them.
  std::vector<std::string> sans = PickFallbackFonts(fedora, false);
  assert(sans.size() == 5);
  assert(sans[0].ends_with("/NotoSans[wght].ttf"));
  assert(sans[1].ends_with("/NotoSansSymbols2-Regular.ttf"));
  assert(sans[2].ends_with("/NotoSansMath-Regular.ttf"));
  assert(sans[3].ends_with("/NotoSansCJK-VF.ttc"));
  assert(sans[4].ends_with("/NotoEmoji-Regular.ttf"));

  // Monospaced: the mono Latin and CJK cuts first in their kinds.
  std::vector<std::string> mono = PickFallbackFonts(fedora, true);
  assert(mono.size() == 7);
  assert(mono[0].ends_with("/NotoSansMono[wght].ttf"));
  assert(mono[1].ends_with("/NotoSans[wght].ttf"));
  assert(mono[4].ends_with("/NotoSansMonoCJK-VF.ttc"));
  assert(mono[5].ends_with("/NotoSansCJK-VF.ttc"));

  // Names match whatever their case (Windows), and a font is used once even
  // when it's on two lists (Symbola: symbols and emoji).
  std::vector<std::string> windows = {"C:\\Windows\\Fonts\\SEGUISYM.TTF", "C:\\Windows\\Fonts\\Symbola.ttf"};
  std::vector<std::string> picked = PickFallbackFonts(windows, false);
  assert(picked.size() == 2 && picked[0] == "C:\\Windows\\Fonts\\SEGUISYM.TTF"); // symbols, then emoji
  picked = PickFallbackFonts({"/fonts/Symbola.ttf"}, false);
  assert(picked.size() == 1);

  assert(PickFallbackFonts({}, true).empty());
}

void test_font_style_face()
{
  std::set<std::string> files = {"/f/Inter-Regular.ttf", "/f/Inter-Bold.ttf", "/f/Inter-Italic.ttf",
                                 "/f/DejaVuSans.ttf", "/f/DejaVuSans-Bold.ttf", "/f/DejaVuSans-Oblique.ttf",
                                 "/f/Inter-BoldItalic.ttf", "/f/DejaVuSans-BoldOblique.ttf",
                                 "assets/uifont.ttf", "assets/uifont-bold.ttf"};
  auto exists = [&](const std::string &path) { return files.count(path) > 0; };
  assert(FindStyleFace("/f/Inter-Regular.ttf", "Bold", exists) == "/f/Inter-Bold.ttf");
  assert(FindStyleFace("/f/Inter-Regular.ttf", "Italic", exists) == "/f/Inter-Italic.ttf");
  assert(FindStyleFace("/f/DejaVuSans.ttf", "Bold", exists) == "/f/DejaVuSans-Bold.ttf");
  assert(FindStyleFace("/f/DejaVuSans.ttf", "Italic", exists) == "/f/DejaVuSans-Oblique.ttf");
  // Bold italic, for the terminal's SGR 1;3
  assert(FindStyleFace("/f/Inter-Regular.ttf", "BoldItalic", exists) == "/f/Inter-BoldItalic.ttf");
  assert(FindStyleFace("/f/DejaVuSans.ttf", "BoldItalic", exists) == "/f/DejaVuSans-BoldOblique.ttf");
  assert(FindStyleFace("assets/uifont.ttf", "Bold", exists) == "assets/uifont-bold.ttf");
  assert(FindStyleFace("assets/uifont.ttf", "Italic", exists).empty());
  assert(FindStyleFace("/other/Inter-Regular.ttf", "Bold", exists).empty());
}

void test_font_config()
{
  Config config;
  config.SetTheme("dark");
  config.font_ui = "assets/uifont.ttf";
  config.font_code = "assets/d2coding.ttf";
  config.font_ui_bold = "/fonts/Plex-Bold.ttf";
  config.font_fallback = {"/fonts/A.ttf", "C:\\Fonts\\\"B\".ttf"};

  // Saved and read back the same, backslashes and quotes and all.
  std::string path = (std::filesystem::temp_directory_path() / "test_font_config.toml").string();
  assert(config.Save(path));
  auto loaded = Config::Load(path);
  if (auto *error = std::get_if<Config::Error>(&loaded)) fprintf(stderr, "%s\n", error->c_str());
  assert(std::holds_alternative<Config>(loaded));
  Config again = std::get<Config>(loaded);
  assert(again.font_fallback == config.font_fallback);
  assert(again.font_ui_bold == "/fonts/Plex-Bold.ttf");
  assert(again.font_ui_italic.empty());
  remove(path.c_str());
}

void test_font_fallback_glyphs()
{
  assert(TTF_Init());
  const Uint32 HANGUL = 0xD55C; // in D2Coding (the code font), not in the UI font
  {
    ResLoader loader = ResLoader::Create();
    loader.AddFont("font.plain", "assets/uifont.ttf", 20);
    loader.AddFont("font.test", "assets/uifont.ttf", 20, TTF_STYLE_NORMAL, {"assets/d2coding.ttf", "/no/such/font.ttf"});
    loader.Load(nullptr);
    ResourcePack &pack = loader.pack;
    assert(!TTF_FontHasGlyph(pack.GetFont("font.plain"), HANGUL));

    // Both handles draw it from the fallback; a missing fallback file is skipped.
    TTF_Font *render_font = pack.GetFont("font.test");
    assert(TTF_FontHasGlyph(render_font, HANGUL));
    {
      ScopedFontPhase layout(pack, FontPhase::LAYOUT);
      assert(TTF_FontHasGlyph(pack.GetFont("font.test"), HANGUL));
    }

    // The fallback follows the font's display size; the layout one stays put.
    ResPackFile *file = nullptr;
    for (ResPackFile &f : pack.files) if (f.id == "font.test") file = &f;
    assert(file && file->fallbacks.size() == 1 && file->layout_fallbacks.size() == 1);
    pack.SetRenderFontSize("font.test", 30.0f);
    assert(TTF_GetFontSize(file->fallbacks[0]) == 30.0f);
    assert(TTF_GetFontSize(file->layout_fallbacks[0]) == 20.0f);
  }
  TTF_Quit();
}

// Text laid out at the base size and drawn at the display scale comes out the
// same width, give or take a pixel: no box overrun at 125% or 175%.
void test_font_widths_scale()
{
  assert(TTF_Init());
  {
    ResLoader loader = ResLoader::Create();
    loader.AddFont("font.code", "assets/d2coding.ttf", 20);
    loader.AddFont("font.ui", "assets/uifont.ttf", 20);
    loader.Load(nullptr);
    ResourcePack &pack = loader.pack;
    const char *text = "for (int i = 0; i < count; i++) total += values[i] * weight; // The quick brown fox";
    for (const char *id : {"font.code", "font.ui"}) {
      int base = 0;
      {
        ScopedFontPhase layout(pack, FontPhase::LAYOUT);
        TTF_MeasureString(pack.GetFont(id), text, 0, 0, &base, nullptr);
      }
      for (float scale : {1.1f, 1.25f, 1.5f, 1.75f, 2.0f}) {
        pack.SetRenderFontSize(id, 20 * scale);
        int drawn = 0;
        TTF_MeasureString(pack.GetFont(id), text, 0, 0, &drawn, nullptr);
        assert(std::abs(drawn / scale - base) <= 1.5f);
      }
      pack.SetLayoutFontSize(id, 25.0f);
      {
        ScopedFontPhase layout(pack, FontPhase::LAYOUT);
        assert(TTF_GetFontSize(pack.GetFont(id)) == 25.0f);
      }
    }
  }
  TTF_Quit();
}

// Names and monospacing straight from the files' tables.
void test_font_face_names()
{
  auto ui = ReadFontFace("assets/uifont.ttf");
  assert(ui && ui->family == "IBM Plex Sans Condensed" && ui->style == "Regular" && !ui->monospace);
  auto bold = ReadFontFace("assets/uifont-Bold.ttf");
  assert(bold && bold->family == "IBM Plex Sans Condensed" && bold->style == "Bold");
  auto code = ReadFontFace("assets/d2coding.ttf");
  assert(code && code->family == "D2Coding" && code->monospace);

  assert(!ReadFontFace("README.md"));
  assert(!ReadFontFace("/no/such/font.ttf"));
}

void test_font_families_grouped()
{
  std::vector<FontFace> faces = {
    {"/f/Sans-Bold.ttf", "Sans", "Bold", false},
    {"/f/Sans-Regular.ttf", "Sans", "Regular", false},
    {"/f/Sans-Italic.ttf", "Sans", "Italic", false},
    {"/f/Thin-Light.ttf", "Thin", "Light", false},
    {"/f/Thin-Book.ttf", "Thin", "Book", false},
    {"/f/Slanted.ttf", "Slanted", "Bold Italic", false},  // no upright face
    {"/f/code.ttf", "code", "Regular", true},
    {"/user/Sans-Regular.ttf", "Sans", "Regular", false}, // installed twice
  };
  std::vector<FontFamily> families = GroupFontFamilies(faces);
  assert(families.size() == 3);
  // Sorted whatever their case.
  assert(families[0].name == "code" && families[0].monospace);
  assert(families[1].name == "Sans");
  assert(families[1].regular == "/f/Sans-Regular.ttf");
  assert(families[1].bold == "/f/Sans-Bold.ttf" && families[1].italic == "/f/Sans-Italic.ttf");
  // The most regular of its upright faces.
  assert(families[2].name == "Thin" && families[2].regular == "/f/Thin-Book.ttf" && families[2].bold.empty());
}

// A font opened from another file in place keeps its display size and the
// ligature setting; a file that won't open leaves it as it was.
void test_font_replace()
{
  assert(TTF_Init());
  {
    ResLoader loader = ResLoader::Create();
    loader.AddFont("font.ui", "assets/uifont.ttf", 20);
    loader.Load(nullptr);
    ResourcePack &pack = loader.pack;
    pack.SetRenderFontSize("font.ui", 30.0f);
    pack.SetLigatures(false);

    assert(pack.ReplaceFont("font.ui", "assets/d2coding.ttf"));
    TTF_Font *font = pack.GetFont("font.ui");
    assert(std::string(TTF_GetFontFamilyName(font)) == "D2Coding");
    assert(TTF_GetFontSize(font) == 30.0f);
    assert(TTF_GetFontDirection(font) == TTF_DIRECTION_INVALID);
    {
      ScopedFontPhase layout(pack, FontPhase::LAYOUT);
      assert(TTF_GetFontSize(pack.GetFont("font.ui")) == 20.0f);
    }

    assert(!pack.ReplaceFont("font.ui", "/no/such/font.ttf"));
    assert(pack.GetFont("font.ui") == font);
    assert(!pack.ReplaceFont("font.nope", "assets/uifont.ttf"));
  }
  TTF_Quit();
}

// Widths come from the cache while the font is unchanged, and are measured
// again once it's resized, replaced or its ligatures switched; unused ones go.
void test_font_measure_cache()
{
  assert(TTF_Init());
  {
    ResLoader loader = ResLoader::Create();
    loader.AddFont("font.ui", "assets/uifont.ttf", 20);
    loader.Load(nullptr);
    ResourcePack &pack = loader.pack;
    const char *text = "The quick brown fox";
    auto measured = [&] {
      int w = 0;
      TTF_MeasureString(pack.GetFont("font.ui"), text, 0, 0, &w, nullptr);
      return w;
    };

    int made = 0;
    TextCache<int> cache;
    for (int i = 0; i < 3; i++) cache.Get(pack.GetFont("font.ui"), text, [&] { return ++made; });
    assert(made == 1 && cache.entries.size() == 1);

    int small = pack.MeasureWidth(pack.GetFont("font.ui"), text);
    assert(small == measured() && pack.MeasureWidth(pack.GetFont("font.ui"), text) == small);
    assert(pack.text_widths.entries.size() == 1);
    assert(pack.MeasureWidth(pack.GetFont("font.ui"), "") == 0 && pack.MeasureWidth(nullptr, text) == 0);

    pack.SetRenderFontSize("font.ui", 30.0f);
    int big = pack.MeasureWidth(pack.GetFont("font.ui"), text);
    assert(big > small && big == measured());

    pack.SetLigatures(false);
    assert(pack.text_widths.entries.empty());
    assert(pack.ReplaceFont("font.ui", "assets/d2coding.ttf"));
    assert(pack.text_widths.entries.empty());
    assert(pack.MeasureWidth(pack.GetFont("font.ui"), text) == measured());

    for (int i = 0; i < 119; i++) pack.text_widths.EndFrame();
    assert(pack.text_widths.entries.size() == 1);
    for (int i = 0; i < 61; i++) pack.text_widths.EndFrame();
    assert(pack.text_widths.entries.empty());
  }
  TTF_Quit();
}

REGISTER_TEST(test_font_fallback_pick);
REGISTER_TEST(test_font_measure_cache);
REGISTER_TEST(test_font_face_names);
REGISTER_TEST(test_font_families_grouped);
REGISTER_TEST(test_font_replace);
REGISTER_TEST(test_font_style_face);
REGISTER_TEST(test_font_config);
REGISTER_TEST(test_font_fallback_glyphs);
REGISTER_TEST(test_font_widths_scale);
