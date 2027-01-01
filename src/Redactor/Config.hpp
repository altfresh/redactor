#pragma once

#include "Ext/HighlightScopes.hpp"
#include "Services/LspService.hpp"
#include "Services/GhCli.hpp"
#include "Terminal/TermColor.hpp"
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>

struct LlmConfig
{
  // Inline completions from the model below, asked for as one types. Off
  // unless turned on: it needs a model server running.
  bool enabled = false;
  std::string provider = "ollama";
  std::string endpoint = "http://localhost:11434/api/generate";
  std::string model = "qwen2.5-coder:1.5b";
  std::string api_key = "";
  int debounce_ms = 350;
  int max_tokens = 64;
  float temperature = 0.2f;

  bool operator==(const LlmConfig &other) const = default;
};

struct EditorConfig
{
  bool word_wrap = false;
  bool auto_close_pairs = true;
  // Faint marks over spaces and tabs, and a guide at each indentation level.
  bool show_whitespace = false;
  bool indent_guides = false;
  // Misspelled words underlined in text files, Markdown and code comments.
  bool spellcheck = true;
  bool line_numbers = true;
  bool minimap = true;
  // The headers of the blocks scrolled past pinned over the text, and a bar
  // above it with the file's path and the blocks at the cursor.
  bool sticky_scroll = true;
  bool breadcrumbs = true;
  bool font_ligatures = true;
  // How many columns a tab is drawn as (1-8).
  int tab_size = 4;
  // Format with the language server on Ctrl+S / :w. [lsp.<name>]
  // format_on_save changes it for that server's files.
  bool format_on_save = false;
  // What a save does to the text first (a .editorconfig overrides these for
  // the files it covers): cut trailing spaces and tabs from every line, and
  // end the file with a line break.
  bool trim_trailing_whitespace = false;
  bool insert_final_newline = false;
  // Files with unsaved changes written without being asked: "off";
  // "after_delay" (autosave_delay_ms after the last edit); or
  // "on_focus_change" (when the window loses focus). The text is written as
  // it is: no format on save and none of the cuts above, which would move
  // text under the cursor of someone still typing.
  std::string autosave = "off";
  int autosave_delay_ms = 1000;
  // Files bigger than this many bytes open without syntax highlighting, fold
  // detection or a language server (so do files with a very long line); 0:
  // no size limit.
  U64 large_file_threshold = 20ull * 1024 * 1024;
  std::vector<std::string> file_exclude = {".git", "node_modules", "target", "build", "vendor", "vendored", ".cache"};

  bool operator==(const EditorConfig &other) const = default;
};

// A colour preset for the terminal (Config::terminal_theme): its terminal.*
// colours.
struct TerminalTheme
{
  const char *id;    // as terminal_theme says it
  const char *name;  // as Settings shows it
  std::vector<std::pair<const char *, Rgba>> colors;
};
auto TerminalThemes() -> const std::vector<TerminalTheme> &;

struct Config
{
  using Error = std::string;

  F32 ui_scale=1;

  std::string theme = "dark";
  std::string keymap_preset = "standard"; // "standard", "vim", "emacs", "sublime"
  std::vector<std::string> terminal_cmd;
  // What a mouse selection in the terminal does when the button comes up:
  // "off", "clipboard" (copy it) or "primary" (the X11/Wayland primary
  // selection, which middle-click pastes). Off on macOS and Windows, where a
  // selection doesn't touch the clipboard until Cmd/Ctrl+C.
#if defined(__linux__) && !defined(__ANDROID__)
  static constexpr const char *DEFAULT_TERMINAL_COPY_ON_SELECT = "primary";
#else
  static constexpr const char *DEFAULT_TERMINAL_COPY_ON_SELECT = "off";
#endif
  std::string terminal_copy_on_select = DEFAULT_TERMINAL_COPY_ON_SELECT;
  // The terminal's font file; empty: font_code's (TerminalFont).
  std::string terminal_font;
  // The terminal's font size, in the units of the code font's (20 at
  // ui_scale 1); the terminal's zoom (Ctrl +/- in it) goes on top.
  static constexpr F32 DEFAULT_TERMINAL_FONT_SIZE = 20.0f;
  F32 terminal_font_size = DEFAULT_TERMINAL_FONT_SIZE;
  static constexpr F32 TERMINAL_FONT_SIZE_MIN = 8.0f;
  static constexpr F32 TERMINAL_FONT_SIZE_MAX = 64.0f;
  // The terminal's row height as a multiple of its font's (1: the font's own).
  F32 terminal_line_height = 1.0f;
  static constexpr F32 TERMINAL_LINE_HEIGHT_MIN = 0.8f;
  static constexpr F32 TERMINAL_LINE_HEIGHT_MAX = 2.0f;
  // Blank space between the terminal's edges and its text, in the units of
  // ui_scale 1 (like foot's `pad`).
  F32 terminal_padding = 0.0f;
  static constexpr F32 TERMINAL_PADDING_MAX = 40.0f;
  // Extra space between the terminal's cells, in the units of ui_scale 1
  // (like foot's `letter-spacing`); ligatures are off while it isn't 0.
  F32 terminal_letter_spacing = 0.0f;
  static constexpr F32 TERMINAL_LETTER_SPACING_MIN = -5.0f;
  static constexpr F32 TERMINAL_LETTER_SPACING_MAX = 20.0f;
  // Bold text (SGR 1) in the 8 basic colours drawn in their bright versions
  // too, as old terminals did; it's drawn in a bold face either way.
  bool terminal_bold_is_bright = false;
  // Rows kept above the screen.
  I32 terminal_scrollback = 5000;
  static constexpr I32 TERMINAL_SCROLLBACK_MAX = 100000;
  // The cursor until a program sets its own (DECSCUSR): "block", "bar" or
  // "underline", blinking or not.
  std::string terminal_cursor_style = "block";
  bool terminal_cursor_blink = false;
  // A colour preset for the terminal (TerminalThemes), over the theme's
  // terminal.* colours and under [colors]; empty: the theme's.
  std::string terminal_theme;
  // On macOS, which Option keys are Alt in the terminal (Esc+key, for
  // Alt+B and the like): "none", "left", "right" or "both". The others type
  // the character Option makes (on many layouts, @, [ or a letter with an
  // accent). Alt is Alt elsewhere.
  std::string terminal_option_as_alt = "none";
  // What a double-click word stops at, besides blanks (foot's defaults and
  // the side of a box, │).
  static constexpr const char *DEFAULT_TERMINAL_WORD_DELIMITERS = ",`|:\"'()[]{}<>\u2502";
  std::string terminal_word_delimiters = DEFAULT_TERMINAL_WORD_DELIMITERS;
  // A coding agent spoken to over ACP (Agent Client Protocol), offered in the
  // Agent panel next to the built-in ones (Claude Code, OpenCode).
  // Whether the Agent panel exists at all: its icon, commands and sessions.
  // Off unless turned on: the agent runs as a local process (npx), which the
  // editor doesn't need. Enable it in redactor.toml with a working agent.
  bool agent_enabled = false;
  // Whether the files an agent's turn changed open for review, one after
  // another, when the turn ends. Off, the turn's "Review all" button still does.
  bool agent_review_after_turn = true;
  // Whether the IDE bridge starts with the app: a local WebSocket server Claude
  // Code connects to (and a lock file under ~/.claude/ide/). "Reconnect IDE
  // Bridge" starts it for the session either way.
  bool claude_bridge = false;
  std::vector<std::string> agent_cmd;
  // The npm package (with version) `npx` runs for the built-in Claude Code agent.
  // Pinned: the adapter's behaviour changes between releases.
  static constexpr const char *DEFAULT_CLAUDE_ACP_PACKAGE = "@agentclientprotocol/claude-agent-acp@0.90.0";
  // The oldest Node.js that adapter runs on (its package.json "engines").
  static constexpr int CLAUDE_ACP_MIN_NODE_MAJOR = 22;
  std::string claude_acp_package = DEFAULT_CLAUDE_ACP_PACKAGE;
  // Prompts saved from the Agent panel's Templates picker, oldest first.
  std::vector<std::string> agent_templates;
  std::vector<std::string> enabled_contexts;
  // The fonts that come with Redactor.
  static constexpr const char *BUNDLED_FONT_UI = "assets/uifont.ttf";
  static constexpr const char *BUNDLED_FONT_CODE = "assets/d2coding.ttf";
  std::string font_ui = BUNDLED_FONT_UI;
  std::string font_code = BUNDLED_FONT_CODE;
  // Bold and italic faces of font_ui, for markdown. Empty: the files next to
  // font_ui named like it ("-Bold", "Regular" -> "Bold"), else made from it.
  std::string font_ui_bold;
  std::string font_ui_italic;
  // Fonts for characters the fonts above don't have, tried before the
  // system's own fallbacks (symbols, CJK, emoji).
  std::vector<std::string> font_fallback;
  // The font file the terminal uses: terminal_font, else font_code.
  auto TerminalFont() const -> const std::string & { return terminal_font.empty() ? font_code : terminal_font; }
  bool vim_mode = false;
  // Which side of the window the sidebar is on: "left" or "right".
  std::string sidebar_side = "left";
  // Activity bar entries left off it: built-in views by the names session.json
  // uses, extension panels by "<plugin>/<panel id>" (see SidebarEntries).
  std::vector<std::string> sidebar_hidden = {"doctor", "debugger", "pulls", "sqlite", "roadmap"};
  // Plugins turned on or off by name, over each one's own `enabled` (the
  // Extensions view's Activate / Deactivate saves here).
  std::vector<std::string> extensions_enabled;
  std::vector<std::string> extensions_disabled;
  // The order of the activity bar entries named here; the rest follow in the default order.
  std::vector<std::string> sidebar_order;
  LlmConfig llm;
  EditorConfig editor;
  PrConfig pr;
  std::unordered_map<std::string, std::string> keybindings;
  // [lsp.<name>] tables: language servers of one's own, or changes to the
  // built-in ones (see LspLaunches).
  std::vector<LspServerConfig> lsp;

  // The theme's colors with color_overrides applied (SetTheme).
  std::unordered_map<std::string, Rgba> colorscheme;
  // [colors]: the colors changed from the theme's, kept across theme changes.
  std::unordered_map<std::string, Rgba> color_overrides;
  // [styles]: the weight/shape (bold/italic) a scope is drawn in, as SegStyleBits
  // (bit 0 bold, bit 1 italic). Applied in GetHighlightScopes; a second syntax
  // axis beyond color (see TxtDrawSeg / the font.code.* variants).
  std::unordered_map<std::string, U8> style_overrides;

  // A config file over Config's own defaults.
  static
  auto Load(std::string_view path) -> std::variant<Config, Error>;

  // A config file's settings over `into`, which keeps whatever the file
  // doesn't set: how the user's redactor.toml goes over the shipped one.
  // Lists (terminal_cmd, font_fallback, ...) are replaced; [keybindings],
  // [colors] and each [lsp.<name>]'s settings go over the ones there.
  // Doesn't SetTheme. On an error `into` may have been partly changed.
  static
  auto LoadOver(Config &into, std::string_view path) -> std::optional<Error>;

  static
  auto ParseHex(std::string_view hex) -> std::optional<Rgba>;
  // Every color a built-in theme ("dark", "light" or "hacker") defines, without [colors].
  static
  auto ThemeColors(std::string_view theme) -> std::unordered_map<std::string, Rgba>;

  auto GetTermColorscheme() -> std::variant<TermColorscheme, Error>;
  auto GetHighlightScopes() -> HighlightScopes;
  // Writes the settings that differ from `defaults`, so a change to the
  // defaults still reaches whoever didn't change that setting themselves.
  auto Save(std::string_view path, const Config &defaults) const -> bool;
  // Against Config's own defaults.
  auto Save(std::string_view path) const -> bool;
  void SetTheme(std::string_view name);
  void ApplyKeymapPreset(const std::string &preset);
  // Whether every setting is in range; else `out_error` says what the first
  // one out of range is.
  bool Validate(std::string &out_error) const;
  // Settings out of range moved to the nearest value in range (NaN to the
  // default), and unknown choices ("autosave", "merge_method") back to the
  // default: one message per setting changed, none when Validate passes.
  auto ClampToValid() -> std::vector<Error>;

  bool operator==(const Config &other) const = default;
};


