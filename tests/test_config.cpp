// Config's Load and Save, key by key: every setting written to redactor.toml
// must read back the same.

#include "test_common.hpp"
#include "Basics/FS.hpp"
#include "Basics/TomlValue.hpp"
#include "Redactor/Config.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <utility>

// The number of fields of an aggregate: the most initializers `T{...}` takes.
// A field added to Config (or one of its tables) changes the count, and the
// static_asserts below send whoever added it here, to give it a row in
// Config.cpp's field tables and a line in _EveryFieldChanged. (Outside the anonymous namespace: its
// conversion is only named in unevaluated code, never defined.)
struct ConfigTestAnyField
{
  template <class T> operator T &() const &&;
};

namespace {

template <class T, size_t... I>
constexpr bool _TakesInitializers(std::index_sequence<I...>)
{
  return requires { T{(void(I), ConfigTestAnyField{})...}; };
}

template <class T, size_t N = 0>
constexpr size_t _FieldCount()
{
  if constexpr (_TakesInitializers<T>(std::make_index_sequence<N + 1>{})) return _FieldCount<T, N + 1>();
  else return N;
}

static_assert(_FieldCount<Config>() == 43, "a Config field was added or removed: add a Key row in Config.cpp and update test_config.cpp");
static_assert(_FieldCount<EditorConfig>() == 18, "an EditorConfig field was added or removed: add a Key row in Config.cpp and update test_config.cpp");
static_assert(_FieldCount<LlmConfig>() == 8, "an LlmConfig field was added or removed: add a Key row in Config.cpp and update test_config.cpp");
static_assert(_FieldCount<PrConfig>() == 3, "a PrConfig field was added or removed: add a Key row in Config.cpp and update test_config.cpp");
static_assert(_FieldCount<LspServerConfig>() == 7, "an LspServerConfig field was added or removed: add a Key row in Config.cpp and update test_config.cpp");

// Text a hand-written or saved value may hold: quotes, a Windows path, line
// breaks (an agent template is a whole prompt), a tab and UTF-8.
const std::string _AWKWARD = "say \"hi\"\n\tto C:\\Users\\me \xC3\xA9\r\nend";

// Every setting changed from Config's defaults (see the field counts above).
auto _EveryFieldChanged() -> Config
{
  Config c;
  const Config d;
  c.ui_scale = 1.5f;
  c.theme = "light";
  c.keymap_preset = "emacs";
  c.terminal_cmd = {"/bin/zsh", "-l"};
  c.terminal_copy_on_select = "clipboard"; // the default is off or primary
  c.terminal_font = "/fonts/term.ttf";
  c.terminal_font_size = 16.5f;
  c.terminal_line_height = 1.3f;
  c.terminal_padding = 6.0f;
  c.terminal_letter_spacing = 1.5f;
  c.terminal_bold_is_bright = !d.terminal_bold_is_bright;
  c.terminal_scrollback = 1234;
  c.terminal_cursor_style = "bar";
  c.terminal_cursor_blink = !d.terminal_cursor_blink;
  c.terminal_theme = "nord";
  c.terminal_option_as_alt = "left";
  c.terminal_word_delimiters = ",;\u2502";
  c.agent_enabled = !d.agent_enabled;
  c.agent_review_after_turn = !d.agent_review_after_turn;
  c.claude_bridge = !d.claude_bridge;
  c.agent_cmd = {"my-agent", "--acp"};
  c.claude_acp_package = "@example/agent@1.2.3";
  c.agent_templates = {"Review this file.", _AWKWARD};
  c.enabled_contexts = {"LSP", "GIT"};
  c.font_ui = "/fonts/ui.ttf";
  c.font_code = "C:\\Fonts\\code.ttf";
  c.font_ui_bold = "/fonts/ui-bold.ttf";
  c.font_ui_italic = "/fonts/ui-italic.ttf";
  c.font_fallback = {"/fonts/cjk.otf", "/fonts/emoji.ttf"};
  c.vim_mode = true;
  c.sidebar_side = "right";
  c.sidebar_hidden = {};
  c.sidebar_order = {"git", "files"};
  c.extensions_enabled = {"sqlite", "zoom"};
  c.extensions_disabled = {"git"};

  c.llm.enabled = !d.llm.enabled;
  c.llm.provider = "openai";
  c.llm.endpoint = "https://example.com/v1";
  c.llm.model = "m-7b";
  c.llm.api_key = "sk-\"secret\"";
  c.llm.debounce_ms = 900;
  c.llm.max_tokens = 128;
  c.llm.temperature = 0.7f;

  c.editor.word_wrap = true;
  c.editor.auto_close_pairs = false;
  c.editor.show_whitespace = true;
  c.editor.indent_guides = true;
  c.editor.spellcheck = false;
  c.editor.line_numbers = false;
  c.editor.minimap = false;
  c.editor.sticky_scroll = false;
  c.editor.breadcrumbs = false;
  c.editor.font_ligatures = false;
  c.editor.tab_size = 2;
  c.editor.format_on_save = true;
  c.editor.trim_trailing_whitespace = true;
  c.editor.insert_final_newline = true;
  c.editor.autosave = "after_delay";
  c.editor.autosave_delay_ms = 2500;
  c.editor.large_file_threshold = 5ull * 1024 * 1024 * 1024;
  c.editor.file_exclude = {".git", "dist"};

  c.pr.gh_path = "/opt/bin/gh";
  c.pr.merge_method = "rebase";
  c.pr.poll_timeout_s = 120;

  c.keybindings["workbench.action.saveFile"] = "Ctrl+Alt+S";
  c.keybindings["editor.action.rename"] = "";

  LspServerConfig server;
  server.name = "mylang";
  server.command = {"mylang-ls", "--stdio"};
  server.extensions = {".my", ".myl"};
  server.root_markers = {"my.toml"};
  server.language_id = "my";
  server.enabled = false;
  server.format_on_save = true;
  c.lsp.push_back(server);
  LspServerConfig plain;
  plain.name = "other";
  plain.command = {"other-ls"};
  plain.format_on_save = false;
  c.lsp.push_back(plain);

  // Neither theme's own colors: those are dropped on load (see _IsThemeColor).
  c.color_overrides["editor.background"] = 0x101820FF;
  c.color_overrides["editor.scrollbar.thumb"] = 0x12345678;
  c.color_overrides["my.extension.color"] = 0xABCDEF01;
  c.style_overrides["editor.scope.keyword"] = kSegStyleBold;
  c.style_overrides["editor.scope.comment"] = kSegStyleItalic;
  c.style_overrides["editor.scope.type"] = (U8)(kSegStyleBold | kSegStyleItalic);
  c.style_overrides["editor.scope.string"] = 0;  // "regular"
  // colorscheme follows from theme and color_overrides.
  c.SetTheme(c.theme);
  return c;
}

// The keys of a TOML file, "table.key"; the tables whose keys are names
// ([keybindings], [colors], [lsp.<name>]) as "keybindings.*", "lsp.*.command".
void _CollectKeys(const toml_table_t *table, const std::string &prefix, std::set<std::string> &out)
{
  for (int i = 0; i < toml_table_len(table); i++) {
    int len = 0;
    const char *raw = toml_table_key(table, i, &len);
    std::string key(raw, len);
    std::string name = prefix == "lsp." ? "*" : key;
    if (const toml_table_t *sub = toml_table_table(table, raw)) {
      _CollectKeys(sub, prefix + name + ".", out);
    } else if (prefix == "keybindings." || prefix == "colors." || prefix == "styles.") {
      out.insert(prefix + "*");
    } else {
      out.insert(prefix + name);
    }
  }
}

auto _SavedKeys(const std::string &path) -> std::set<std::string>
{
  std::optional<std::string> text = FS::ReadRawFileString(path);
  assert(text);
  char errbuf[256];
  TomlDoc doc(toml_parse(text->data(), errbuf, sizeof errbuf));
  if (!doc.table) printf("saved config doesn't parse: %s\n%s\n", errbuf, text->c_str());
  assert(doc.table);
  std::set<std::string> keys;
  _CollectKeys(doc.table, "", keys);
  return keys;
}

// Every key Save writes. A key Save starts writing must be added here (and so
// to _EveryFieldChanged, or the test can't see it written).
const std::set<std::string> _ALL_KEYS = {
  "theme", "keymap_preset", "ui_scale", "terminal_cmd", "terminal_copy_on_select", "terminal_font", "terminal_font_size", "terminal_line_height", "terminal_padding",
  "terminal_letter_spacing", "terminal_bold_is_bright", "terminal_scrollback", "terminal_cursor_style", "terminal_cursor_blink",
  "terminal_theme", "terminal_option_as_alt", "terminal_word_delimiters", "agent_enabled", "agent_review_after_turn", "claude_bridge", "agent_cmd", "claude_acp_package",
  "agent_templates", "font_ui", "font_code", "font_ui_bold", "font_ui_italic", "font_fallback", "vim_mode",
  "sidebar_side", "sidebar_hidden", "sidebar_order", "extensions_enabled", "extensions_disabled",
  "debug.enabled_contexts",
  "editor.word_wrap", "editor.auto_close_pairs", "editor.show_whitespace", "editor.indent_guides",
  "editor.spellcheck", "editor.line_numbers", "editor.minimap", "editor.sticky_scroll", "editor.breadcrumbs",
  "editor.font_ligatures", "editor.tab_size", "editor.format_on_save", "editor.trim_trailing_whitespace",
  "editor.insert_final_newline", "editor.autosave", "editor.autosave_delay_ms", "editor.large_file_threshold",
  "editor.file_exclude",
  "pr.gh_path", "pr.merge_method", "pr.poll_timeout_s",
  "keybindings.*",
  "llm.enabled", "llm.provider", "llm.endpoint", "llm.model", "llm.api_key", "llm.debounce_ms",
  "llm.max_tokens", "llm.temperature",
  "colors.*",
  "styles.*",
  "lsp.*.enabled", "lsp.*.command", "lsp.*.extensions", "lsp.*.root_markers", "lsp.*.language_id",
  "lsp.*.format_on_save",
};

void _AssertSameKeys(const std::set<std::string> &saved, const std::set<std::string> &expected)
{
  for (const std::string &key : expected) {
    if (!saved.contains(key)) printf("not saved: %s\n", key.c_str());
  }
  for (const std::string &key : saved) {
    if (!expected.contains(key)) printf("saved but not in the test: %s\n", key.c_str());
  }
  assert(saved == expected);
}

} // namespace

// Every setting changed, saved and loaded into a fresh Config: the same Config
// comes back, and the file has every key.
void test_config_round_trip_every_key()
{
  std::string path = (TestTempDir("config_round_trip") / "redactor.toml").string();
  Config original = _EveryFieldChanged();
  const Config defaults;
  // Each field really differs from the default (a field left at its default
  // isn't written, and its round trip proves nothing).
  assert(original.ui_scale != defaults.ui_scale && original.llm != defaults.llm && original.pr != defaults.pr);
  assert(original.editor.tab_size != defaults.editor.tab_size && original.editor.file_exclude != defaults.editor.file_exclude);

  assert(original.Save(path));
  _AssertSameKeys(_SavedKeys(path), _ALL_KEYS);

  auto loaded = Config::Load(path);
  if (auto *error = std::get_if<Config::Error>(&loaded)) printf("load: %s\n", error->c_str());
  assert(std::holds_alternative<Config>(loaded));
  Config &back = std::get<Config>(loaded);
  assert(back.agent_templates == original.agent_templates);
  assert(back.editor == original.editor);
  assert(back.llm == original.llm);
  assert(back.lsp == original.lsp);
  assert(back.color_overrides == original.color_overrides);
  assert(back.style_overrides == original.style_overrides);
  assert(back == original);

  // Saving what was loaded writes the same file.
  std::string first = *FS::ReadRawFileString(path);
  assert(back.Save(path));
  assert(*FS::ReadRawFileString(path) == first);
}
REGISTER_TEST(test_config_round_trip_every_key);

// The user's redactor.toml goes over the shipped one: Save writes what differs
// from the shipped settings (including a value set back to Config's own
// default), and LoadOver of the shipped settings reads the same settings back.
void test_config_round_trip_over_shipped_defaults()
{
  std::string path = (TestTempDir("config_round_trip_over") / "redactor.toml").string();
  Config shipped;
  shipped.ui_scale = 1.25f;
  shipped.editor.tab_size = 8;
  shipped.editor.minimap = false;
  shipped.sidebar_hidden = {"doctor"};
  shipped.keybindings["workbench.action.saveFile"] = "Ctrl+S";
  shipped.color_overrides["my.extension.color"] = 0x11223344;

  Config user = shipped;
  user.editor.tab_size = Config{}.editor.tab_size;  // back to Config's default, not the shipped one
  user.editor.word_wrap = true;
  user.sidebar_hidden = {};
  user.keybindings["workbench.action.saveFile"] = "Ctrl+Alt+S";
  user.color_overrides["my.extension.color"] = 0x55667788;
  assert(user.Save(path, shipped));

  std::set<std::string> keys = _SavedKeys(path);
  assert((keys == std::set<std::string>{"editor.tab_size", "editor.word_wrap", "sidebar_hidden", "keybindings.*", "colors.*"}));

  Config back = shipped;
  std::optional<Config::Error> error = Config::LoadOver(back, path);
  assert(!error);
  back.SetTheme(back.theme);
  user.SetTheme(user.theme);
  assert(back == user);

  // Nothing changed: nothing but the header comment.
  assert(shipped.Save(path, shipped));
  assert(_SavedKeys(path).empty());
}
REGISTER_TEST(test_config_round_trip_over_shipped_defaults);

// Hand-written values Save wouldn't write: an integer where a float goes, and
// [editor] file_exclude, which the file tree and @file mentions skip.
void test_config_load_hand_written_values()
{
  std::string path = (TestTempDir("config_hand_written") / "redactor.toml").string();
  std::ofstream(path) << "ui_scale = 2\n"
                         "[llm]\ntemperature = 1\n"
                         "[editor]\nfile_exclude = [\"out\", \".git\"]\n";
  auto loaded = Config::Load(path);
  assert(std::holds_alternative<Config>(loaded));
  Config c = std::get<Config>(loaded); // a copy: `loaded` is replaced below
  assert(c.ui_scale == 2.0f);
  assert(c.llm.temperature == 1.0f);
  assert((c.editor.file_exclude == std::vector<std::string>{"out", ".git"}));

  // The terminal's copy-on-select: one of three, on Linux the primary
  // selection by default and off elsewhere
  assert(c.terminal_copy_on_select == Config::DEFAULT_TERMINAL_COPY_ON_SELECT);
#if defined(__APPLE__) || defined(_WIN32)
  assert(c.terminal_copy_on_select == "off");
#endif
  std::ofstream(path) << "terminal_copy_on_select = \"clipboard\"\n";
  loaded = Config::Load(path);
  assert(std::get<Config>(loaded).terminal_copy_on_select == "clipboard");
  std::ofstream(path) << "terminal_copy_on_select = \"always\"\n";
  loaded = Config::Load(path);
  assert(std::holds_alternative<Config::Error>(loaded));
  assert(std::get<Config::Error>(loaded).find("terminal_copy_on_select") != std::string::npos);

  // The terminal's font: the code font's unless set, its size a number.
  assert(c.terminal_font.empty() && c.TerminalFont() == c.font_code);
  assert(c.terminal_font_size == Config::DEFAULT_TERMINAL_FONT_SIZE);
  std::ofstream(path) << "terminal_font = \"/fonts/term.ttf\"\nterminal_font_size = 15\n";
  loaded = Config::Load(path);
  assert(std::get<Config>(loaded).TerminalFont() == "/fonts/term.ttf");
  assert(std::get<Config>(loaded).terminal_font_size == 15.0f);
  std::ofstream(path) << "terminal_font_size = \"big\"\n";
  loaded = Config::Load(path);
  assert(std::holds_alternative<Config::Error>(loaded));
  assert(std::get<Config::Error>(loaded) == "invalid value for terminal_font_size");

  // Line height and padding: the font's own and none, unless set.
  assert(c.terminal_line_height == 1.0f && c.terminal_padding == 0.0f);
  std::ofstream(path) << "terminal_line_height = 1.2\nterminal_padding = 4\n";
  loaded = Config::Load(path);
  assert(std::get<Config>(loaded).terminal_line_height == 1.2f && std::get<Config>(loaded).terminal_padding == 4.0f);
  std::ofstream(path) << "terminal_padding = true\n";
  loaded = Config::Load(path);
  assert(std::get<Config::Error>(loaded) == "invalid value for terminal_padding");
  std::ofstream(path) << "terminal_cursor_blink = \"yes\"\n";
  loaded = Config::Load(path);
  assert(std::get<Config::Error>(loaded) == "invalid value for terminal_cursor_blink (true or false)");
  std::ofstream(path) << "terminal_scrollback = 20000\nterminal_cursor_style = \"bar\"\nterminal_theme = \"dracula\"\n";
  loaded = Config::Load(path);
  assert(std::get<Config>(loaded).terminal_scrollback == 20000 && std::get<Config>(loaded).terminal_cursor_style == "bar");
  assert(std::get<Config>(loaded).terminal_theme == "dracula");
  // Option as Alt: off by default (Option types its characters)
  assert(Config().terminal_option_as_alt == "none");

  std::ofstream(path) << "[editor]\nfile_exclude = [\"out\", 3]\n";
  loaded = Config::Load(path);
  assert(std::holds_alternative<Config::Error>(loaded));
  assert(std::get<Config::Error>(loaded).find("editor.file_exclude") != std::string::npos);
}
REGISTER_TEST(test_config_load_hand_written_values);

// [styles] marks a syntax scope bold and/or italic, and it flows into the
// highlight scopes as a second axis beyond color.
void test_config_scope_styles()
{
  std::string path = (TestTempDir("config_styles") / "redactor.toml").string();
  std::ofstream(path) << "[styles]\n"
                         "\"editor.scope.keyword\" = \"bold\"\n"
                         "\"editor.scope.comment\" = \"italic\"\n"
                         "\"editor.scope.type\" = \"bold italic\"\n"
                         "\"editor.scope.function\" = \"regular\"\n";
  auto loaded = Config::Load(path);
  assert(std::holds_alternative<Config>(loaded));
  Config c = std::get<Config>(loaded);

  HighlightScopes hl = c.GetHighlightScopes();
  auto st = [&](const char *scope) { return hl.GetOr(hl.Map(scope), {0}); };
  assert(st("editor.scope.keyword").bold && !st("editor.scope.keyword").italic);
  assert(!st("editor.scope.comment").bold && st("editor.scope.comment").italic);
  assert(st("editor.scope.type").bold && st("editor.scope.type").italic);
  assert(!st("editor.scope.function").bold && !st("editor.scope.function").italic);

  // An unknown weight word is rejected with a message naming the scope.
  std::ofstream(path) << "[styles]\n\"editor.scope.keyword\" = \"heavy\"\n";
  loaded = Config::Load(path);
  assert(std::holds_alternative<Config::Error>(loaded));
  assert(std::get<Config::Error>(loaded).find("editor.scope.keyword") != std::string::npos);
}
REGISTER_TEST(test_config_scope_styles);

// Out-of-range values move to the nearest valid one, unknown choices and NaN
// to the default; the settings in range stay as they are.
void test_config_clamp_to_valid()
{
  Config ok;
  assert(ok.ClampToValid().empty());
  Config c = _EveryFieldChanged();
  std::string why;
  assert(c.Validate(why) && why.empty());
  assert(c.ClampToValid().empty());

  c.ui_scale = 9.0f;
  c.editor.tab_size = 100;
  c.editor.autosave = "sometimes";
  c.editor.autosave_delay_ms = 5;
  c.pr.merge_method = "fast-forward";
  c.pr.gh_path = "";
  c.pr.poll_timeout_s = 1;
  c.llm.temperature = NAN;
  c.llm.max_tokens = 0;
  assert(!c.Validate(why) && why.find("ui_scale") != std::string::npos);
  Config before = c;
  std::vector<Config::Error> problems = c.ClampToValid();
  for (const auto &p : problems) printf("  %s\n", p.c_str());
  assert(problems.size() == 9);
  assert(problems[0] == "ui_scale must be between 0.25 and 5 (was 9, using 5)");
  // Messages come in the field table's order (the order Save writes), not a fixed one.
  assert(std::any_of(problems.begin(), problems.end(), [](const Config::Error &p) {
    return p.find("editor.autosave must be \"off\", \"after_delay\" or \"on_focus_change\"") == 0;
  }));
  const Config d;
  assert(c.ui_scale == 5.0f);
  assert(c.editor.tab_size == 8);
  assert(c.editor.autosave == d.editor.autosave);
  assert(c.editor.autosave_delay_ms == 100);
  assert(c.pr.merge_method == d.pr.merge_method);
  assert(c.pr.gh_path == d.pr.gh_path);
  assert(c.pr.poll_timeout_s == 10);
  assert(c.llm.temperature == d.llm.temperature);
  assert(c.llm.max_tokens == 1);
  assert(c.Validate(why));
  // Everything else as it was.
  before.ui_scale = c.ui_scale;
  before.editor.tab_size = c.editor.tab_size;
  before.editor.autosave = c.editor.autosave;
  before.editor.autosave_delay_ms = c.editor.autosave_delay_ms;
  before.pr = c.pr;
  before.llm.temperature = c.llm.temperature;
  before.llm.max_tokens = c.llm.max_tokens;
  assert(before == c);

  // Below the range goes to the bottom of it.
  c.ui_scale = 0.0f;
  c.editor.tab_size = -3;
  assert(c.ClampToValid().size() == 2 && c.ui_scale == 0.25f && c.editor.tab_size == 1);

  // The terminal's font size, both ends.
  c.terminal_font_size = 200.0f;
  assert(c.ClampToValid().size() == 1 && c.terminal_font_size == Config::TERMINAL_FONT_SIZE_MAX);
  c.terminal_font_size = 1.0f;
  assert(c.ClampToValid().size() == 1 && c.terminal_font_size == Config::TERMINAL_FONT_SIZE_MIN);
  c.terminal_line_height = 0.1f;
  c.terminal_padding = -5.0f;
  assert(c.ClampToValid().size() == 2);
  assert(c.terminal_line_height == Config::TERMINAL_LINE_HEIGHT_MIN && c.terminal_padding == 0.0f);
  c.terminal_line_height = 9.0f;
  c.terminal_padding = 500.0f;
  assert(c.ClampToValid().size() == 2);
  assert(c.terminal_line_height == Config::TERMINAL_LINE_HEIGHT_MAX && c.terminal_padding == Config::TERMINAL_PADDING_MAX);
  // Unknown choices go back to the default, numbers into range.
  c.terminal_cursor_style = "beam";
  c.terminal_option_as_alt = "meta";
  c.terminal_theme = "no-such-theme";
  c.terminal_scrollback = -1;
  c.terminal_letter_spacing = 99.0f;
  problems = c.ClampToValid();
  assert(problems.size() == 5);
  assert(c.terminal_cursor_style == "block" && c.terminal_option_as_alt == "none" && c.terminal_theme.empty());
  assert(c.terminal_scrollback == 0 && c.terminal_letter_spacing == Config::TERMINAL_LETTER_SPACING_MAX);
  c.terminal_theme = "solarized-light";
  assert(c.ClampToValid().empty());

  // NaN by hand in the file: Validate used to let it through.
  std::string path = (TestTempDir("config_nan") / "redactor.toml").string();
  std::ofstream(path) << "ui_scale = nan\n";
  auto loaded = Config::Load(path);
  assert(std::holds_alternative<Config>(loaded));
  Config &n = std::get<Config>(loaded);
  assert(std::isnan(n.ui_scale) && !n.Validate(why));
  assert(n.ClampToValid().size() == 1 && n.ui_scale == d.ui_scale);
}
REGISTER_TEST(test_config_clamp_to_valid);

// The terminal's colours: SGR's order (magenta 35 before cyan 36), a preset
// over the theme's, [colors] over both, and the selection's from them.
void test_config_terminal_colors()
{
  Config c;
  c.SetTheme("dark");
  auto scheme = std::get<TermColorscheme>(c.GetTermColorscheme());
  assert(scheme.dark[int(TermColor::Kind::MAGENTA) - 1] == c.colorscheme.at("terminal.magenta"));
  assert(scheme.dark[int(TermColor::Kind::CYAN) - 1] == c.colorscheme.at("terminal.cyan"));
  assert(scheme.light[int(TermColor::Kind::MAGENTA) - 1] == c.colorscheme.at("terminal.light_magenta"));
  // The dark theme's magenta isn't its yellow (it was)
  assert(c.colorscheme.at("terminal.magenta") != c.colorscheme.at("terminal.yellow"));
  assert(c.colorscheme.at("terminal.light_magenta") != c.colorscheme.at("terminal.light_yellow"));
  // No selection colours in the theme: the text's swapped
  assert(scheme.selection_bg == scheme.default_text && scheme.selection_fg == scheme.background);

  // A preset over the theme
  c.terminal_theme = "dracula";
  scheme = std::get<TermColorscheme>(c.GetTermColorscheme());
  assert(scheme.background == 0x282A36FF && scheme.default_text == 0xF8F8F2FF);
  assert(scheme.dark[int(TermColor::Kind::MAGENTA) - 1] == 0xFF79C6FF);
  assert(scheme.selection_bg == 0x44475AFF);
  // [colors] over the preset
  c.color_overrides["terminal.background"] = 0x000000FF;
  scheme = std::get<TermColorscheme>(c.GetTermColorscheme());
  assert(scheme.background == 0x000000FF && scheme.default_text == 0xF8F8F2FF);

  // Every preset has every colour (none falls through to the theme's)
  for (const TerminalTheme &theme : TerminalThemes()) {
    assert(theme.colors.size() == 20);
    for (const auto &[key, color] : theme.colors) assert(color != 0);
  }
}
REGISTER_TEST(test_config_terminal_colors);
