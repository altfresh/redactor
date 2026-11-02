#pragma once
#include "SDL3/SDL_events.h"
#include "SDL3/SDL_misc.h"
#include "Teletype.hpp"
#include "Terminal/TermColor.hpp"
#include "VtWindow.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Gfx/Graphics.hpp"
#include "UI/Scrollbar.hpp"

struct TermSearchMatch {
  I64 logical_y = 0;
  int col_start = 0;
  int col_end = 0;
};

struct TerminalUI
{
  Rect m_viewport;
  // A cell's size: the font's width, and its height times line_height.
  Vector2f m_chr_dims = {8, 16};
  // The first cell's top-left corner: the viewport's, past the padding.
  Vector2f m_text_origin = {0, 0};
  // Set by the window each frame, from terminal_line_height and
  // terminal_padding: the row height as a multiple of the font's, and the
  // blank space between the viewport's edges and the text, in layout units.
  F32 line_height = 1.0f;
  F32 padding = 0.0f;
  Teletype m_tty;
  VtWindow m_vt;
  TermColorscheme colorscheme;

  std::string title = "Terminal";
  bool is_focused = false;
  // is_focused follows the UI's focused element every frame (the terminal
  // area being clicked), so setting it alone doesn't stick: this makes the
  // terminal area the focused element on its next frame.
  bool focus_requested = false;
  I64 scroll_offset = 0;  // lines up into the scrollback, 0: at the bottom
  // Over the scrollback, laid out as it's drawn.
  Scrollbar scrollbar;
  bool selecting = false;
  Vector2i sel_start = {0,0};
  Vector2i sel_end = {0,0};
  // m_vt.rows_scrolled when the selection was last moved with the text.
  U64 sel_rows_scrolled = 0;
  // What a drag selects in: cells (a press), words (a double-click), lines
  // (a triple-click). The anchor is the unit that was pressed; the selection
  // runs from it to the unit under the pointer.
  enum class SelUnit : U8 { CELL, WORD, LINE };
  SelUnit sel_unit = SelUnit::CELL;
  Vector2i sel_anchor_start = {0, 0};
  Vector2i sel_anchor_end = {0, 0};
  // A word or line was selected: with sel_start == sel_end that's one cell,
  // not nothing (a one-letter word).
  bool sel_active = false;
  // An Alt+drag: the rectangle between sel_start and sel_end, not the text
  // running from one to the other.
  bool sel_block = false;
  // What letting go of a drag does with the selection (the
  // terminal_copy_on_select setting; the window sets it each frame).
  enum class CopyOnSelect : U8 { OFF, CLIPBOARD, PRIMARY };
  CopyOnSelect copy_on_select = CopyOnSelect::OFF;
  static auto ParseCopyOnSelect(std::string_view value) -> CopyOnSelect;

  // The rest of the terminal_* settings, also set by the window each frame.
  // Extra space between cells (glyphs are drawn one by one while it isn't
  // 0, without ligatures).
  F32 letter_spacing = 0.0f;
  // Bold text in the 8 basic colours drawn in their bright versions.
  bool bold_is_bright = false;
  // The cursor until a program sets its own.
  VtWindow::CursorStyle default_cursor_style = VtWindow::CursorStyle::Block;
  bool default_cursor_blink = false;
  // When the cursor last came back on: typing keeps a blinking one shown.
  Uint64 blink_epoch = 0;
  // Synchronized output (VtWindow::synchronized): the block being drawn
  // around, and since when. One that hasn't ended after SYNC_TIMEOUT_MS
  // shows as it is, so a program that never ends it can't freeze the view.
  static constexpr Uint64 SYNC_TIMEOUT_MS = 150;
  U64 sync_count_seen = 0;
  Uint64 sync_since = 0;
  // Which Option keys are Alt on macOS (Esc+key); the others type what
  // Option makes. Alt is always Alt elsewhere.
  enum class OptionAsAlt : U8 { NONE, LEFT, RIGHT, BOTH };
  OptionAsAlt option_as_alt = OptionAsAlt::NONE;
  static auto ParseOptionAsAlt(std::string_view value) -> OptionAsAlt;
  // Whether the Alt held in `mod` is one to send as Esc+key.
  auto AltIsMeta(SDL_Keymod mod) const -> bool;
  // What a double-click word stops at, besides blanks (UTF-8).
  void SetWordDelimiters(std::string_view utf8);
  std::u32string word_delimiters = U",`|:\"'()[]{}<>\u2502";
  std::string word_delimiters_utf8 = ",`|:\"'()[]{}<>\u2502";
  // An Alt+key went as Esc+key: the text the key makes too ("∫" for
  // Option+B on macOS) isn't sent after it.
  bool drop_text_input = false;

  // Process Exit & Restart State
  bool is_process_exited = false;
  int exit_code = 0;

  // In-Buffer Search State
  bool search_open = false;
  std::string search_query = "";
  std::vector<TermSearchMatch> search_matches;
  int search_selected_match = -1;

  float last_mouse_x = 0;
  float last_mouse_y = 0;
  // Mouse reports: the button whose press went to the program (0 left,
  // 1 middle, 2 right; -1 none), so its drags go too, and the cell a motion
  // was last reported in (one report a cell, not one a pixel).
  int mouse_button_held = -1;
  Vector2i mouse_last_cell = {-1, -1};
  // Focus reports (?1004): whether this window has the system's focus (the
  // window tells its terminals), and what the program was last told.
  bool window_focused = true;
  bool focus_reported = false;

  // Text to type into the shell once it's ready for it (see PasteWhenReady).
  std::string pending_paste;
  Uint64 pending_paste_since = 0;

  // Remote Terminal State
  struct RemoteClient *remote_client = nullptr;
  std::string remote_session_id;
  // Directory the shell was started in, and whether anything was typed into it.
  // Opening a folder moves an untouched terminal there (see OpenTerminalsInFolder).
  std::string cwd;
  bool has_input = false;
  // Bytes to the program, as a key press would send them; Send for those
  // that aren't input (focus reports), so they don't count as has_input.

  TerminalUI(const std::vector<std::string> &cmd, TermColorscheme colorscheme, const std::string &cwd = "");
  TerminalUI(struct RemoteClient *client, const std::string &session_id, TermColorscheme colorscheme, int cols = 80, int rows = 25);

  auto SetViewport(Rect rect, ResourcePack &res) -> void;
  auto Event(SDL_Event &event) -> bool;
  auto ScrollbarEvent(SDL_Event &event) -> bool;
  auto Write(std::span<U8> bytes) -> void;
  auto Send(std::string_view bytes) -> void;
  // A mouse report: button code (with its modifier bits) at a 1-based cell.
  auto SendMouse(int code, Vector2i cell, bool release) -> void;
  // The 1-based cell under a point, as mouse reports count them.
  auto MouseCell(F32 x, F32 y) const -> Vector2i;
  auto Draw(ResourcePack &res, GfxBuilder &gfx) -> void;
  auto Pump() -> void;
  // Kitty keyboard protocol with key text (flag 16): a key's sequence held
  // until text input brings its text; another key or the next frame sends
  // it without.
  std::string kitty_pending;
  auto FlushKittyPending() -> void;
  // Shell integration (OSC 133 marks): scrolls the previous (dir < 0) or
  // next prompt to the top of the view; false if there's none.
  auto JumpToPrompt(int dir) -> bool;
  // Selects a command's output, up to the next prompt: at the bottom, the
  // last command's; scrolled up, the first one starting in view (else the
  // last above it). False if there's none.
  auto SelectCommandOutput() -> bool;
  void OnRemoteOutput(std::string_view bytes);
  void OnRemoteExit(int code);
  auto GetSelectedText() -> std::string;
  auto CopyToClipboard() -> void;
  auto PasteFromClipboard() -> void;
  // Middle-click: the primary selection with copy_on_select = PRIMARY (as on
  // Linux), else the clipboard.
  auto PasteFromSelection() -> void;
  // Types `text` as a paste: with bracketed paste on (the shell asked for it),
  // line breaks in it don't run anything.
  auto Paste(std::string_view text) -> void;
  // Pastes `text` once the shell has started and turned bracketed paste on,
  // so it lands at the prompt and isn't run. A shell that never does gets a
  // one-line text after a moment; anything longer goes to the clipboard,
  // since its line breaks would run its lines one by one.
  auto PasteWhenReady(std::string text) -> void;

  void UpdateSearchMatches();
  void SearchNextMatch();
  void SearchPrevMatch();
  void Restart();
  // The cell at (col, row) of the text, rows < 0 in the scrollback; null
  // outside it.
  auto CellAt(I64 col, I64 row) const -> const VtWindow::Cell *;
  // How many cells row `row` has (scrollback rows keep the width they had),
  // and whether its text runs on into the next row (an autowrap).
  auto RowLength(I64 row) const -> I64;
  auto RowWrapped(I64 row) const -> bool;
  // The cell under window point (x, y), its column clamped to the text.
  auto CellUnder(F32 x, F32 y) const -> Vector2i;
  // The word or line (or cell) at `at`, from `start` to `end` inclusive.
  void UnitRange(Vector2i at, SelUnit unit, Vector2i &start, Vector2i &end) const;
  // Selects from the anchor to the unit at `at`.
  void ExtendSelection(Vector2i at);
  // Whether the cell at (col, row) is in the selection, if there is one.
  auto InSelection(I64 col, I64 row) const -> bool;
  // Held with a click on a URL to open it: Cmd on macOS, Ctrl elsewhere.
  static auto UrlModifier() -> SDL_Keymod;
  // The http(s) URL over the cell at `at`, if it's on one.
  auto UrlAt(Vector2i at) const -> std::string;
  // Opens a clicked URL; tests swap it so nothing opens a browser.
  bool (*open_url)(const char *url) = SDL_OpenURL;
  // Writes program output to the screen, keeping the selection on its text.
  void WriteOutput(std::span<U8> bytes);

  static auto TranslateKey(const SDL_KeyboardEvent &key, bool alt_is_meta = true, bool app_cursor = false) -> std::string;
};