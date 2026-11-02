# Terminal Roadmap: making it a daily driver

Supersedes the feature lists in `terminal-prd.md`, which no longer match the
code. Reference terminal for "what a modern terminal does": foot
(<https://codeberg.org/dnkl/foot>). Conformance checks: `vttest`, `esctest`.

Code: `src/Terminal/VtWindow.cpp` (parser and screen state),
`src/Terminal/TerminalUI.cpp` (input, selection, drawing),
`src/Redactor/Redactor_Views_Dock.cpp` (`PutTerminalArea`: tab bar, toolbar,
`--terminal` title bar), tests in `tests/test_terminal.cpp`.

## Open questions

- **Own parser or a library?** Phase 2 is mostly protocol work an existing
  VT library already does. Candidates, behind the existing `VtWindow`
  interface: libvterm (C, MIT, used by Neovim and Vim; mature, weaker on reflow
  and newer protocols) or libghostty-vt (Ghostty's core with a C API; the most
  complete, but needs a Zig toolchain and its API is still settling; check
  before committing). foot is MIT but not a library (its parser is tied to
  Wayland), so it's a checklist, not a base. Decide before starting Phase 2.

  **Decided (2026-11-02): our own parser.** A libvterm 0.3.3 spike behind the
  same `VtWindow` (#546, closed) passed every TerminalUI and app test, but it
  was slower (7.3 against our 11.1 MB/s then) and has gaps:
  - `CSI s` is always DECSLRM (it homes the cursor instead of saving it);
  - no SGR 58 (underline colour); `58;2;r;g;b` reset the colours;
  - an ESC inside a DCS prints the rest of the sequence;
  - no `CSI 18 t` reply.

  Where libvterm was right and our own tests encoded our behaviour, now
  taken over:
  - reflow on resize;
  - `ESC # 8` (DECALN) fills the screen with `E`;
  - U+FFFD for a bad UTF-8 byte (a sequence cut short, a byte no character
    starts with), where a lone byte printed as Latin-1;
  - `?1049h` keeps the cursor where it was, as in xterm.

  libghostty-vt is the next library to look at if one is wanted.
- **What exactly is wrong with the `--terminal` toolbar?** Known from the code
  (see Phase 0), but needs a screenshot of the reported bug.

## Phase 0: daily-driver blockers

- [x] Selection: a press outside the text area (tab bar, toolbar, title bar)
      no longer starts a selection; a lost release no longer leaves the
      selection following the pointer ("everything above the click gets
      selected").
- [x] Selection stays on its text when output scrolls it into the scrollback.
- [x] Shift+drag (and Shift+double/triple-click) selects even while a program
      reads the mouse (Claude Code, vim, tmux).
- [x] Double-click selects a word (foot's default delimiters; paths and wide
      characters stay whole), triple-click a line; dragging after extends by
      words or lines. Copying no longer puts a space after each wide
      character.
- [x] Alt (Option) + drag selects a block.
- [x] A plain click on a URL opened it, though the hover underline showed only
      with Ctrl held: now Cmd+click on macOS, Ctrl+click elsewhere, for both.
- [x] Copy-on-select is a setting, `terminal_copy_on_select`: `off` (default on
      macOS and Windows), `clipboard`, or `primary` (default on Linux; the
      primary selection, which middle-click pastes there).
- [x] Wrapped lines: autowrapped rows are marked (`ATTR_WRAPPED` on the row's
      last cell, so it follows the row into the scrollback); copying joins
      them and drops the trailing blanks of rows that really end. A resize
      wraps the lines again (reflow, Phase 2).
- [x] SGR: style codes (bold, italic, underline...) no longer reset the
      foreground colour (`\e[31;1m` was uncoloured); underline colour (58)
      and `CSI > 4;2 m` (vim's modifyOtherKeys) no longer read as colour
      codes; colon sub-parameters (`38:2::r:g:b`, `4:3`) parse; reverse video
      is a cell attribute (SGR 7/27, defaults included).
- [x] Character sets: `ESC ( B` (in `tput sgr0` for xterm-256color) printed a
      stray `B`. `ESC (`/`)` now designate G0/G1 with DEC special graphics
      (line drawing), SI/SO switch them, other `ESC <intermediate> <final>`
      sequences are swallowed. (DECSC/DECRC don't save the charsets or SGR
      state yet.)
- [x] Parse and skip DCS / APC / SOS / PM instead of printing their contents
      (up to ST; CAN/SUB abort; payloads aren't buffered). Answering
      XTGETTCAP / DECRQSS and drawing sixel / kitty images is Phase 2-3.
- [x] Set `TERM=xterm-256color`, `COLORTERM=truecolor`, `TERM_PROGRAM=Redactor`
      for the shell on Unix, local and remote (launched from Finder it got no
      `TERM`; launched from another terminal it got that one's). Windows
      (ConPTY) unchanged. A `terminal.term` setting can come with Phase 1.
- [x] Toolbar: one button size and one 12px icon size, vertically centred
      (the zoom buttons were 18px icons with 10px padding, taller than the bar,
      and sat below the window buttons); "+" and "||" are icons now; a divider
      between the terminal's buttons and the window's.
- [x] Window buttons on the left on macOS in `--terminal` mode, in its order
      (close, minimize, maximize); on the right, after a divider, elsewhere.
- [x] Active terminal tab: its accent stays a left border (decided).

## Phase 1: settings (Terminal section in SettingsView)

- [x] Font family and size of its own: `terminal_font` (empty: the code
      font) and `terminal_font_size` (20, the code font's), in a Terminal
      section of Settings. The terminal's zoom (`terminal_font_scale`) goes on
      top, per window, kept in the session.
- [x] Line height (`terminal_line_height`, a multiple of the font's, 0.8 to
      2, glyphs centred in the row) and padding around the text
      (`terminal_padding`, like foot's `pad`), in Settings > Terminal.
- [x] Bold (SGR 1/22) in a bold face (the font's own Bold file next to it,
      else made bold), glyph by glyph in its cell; `terminal_bold_is_bright`
      for the old bright-colour bold. `terminal_letter_spacing` (glyphs drawn
      one by one, no ligatures, while it isn't 0).
- [x] `terminal_scrollback` (5000), `terminal_cursor_style` (block, bar,
      underline) and `terminal_cursor_blink`: the terminal's cursor until a
      program sets one (DECSCUSR 1-6; 0 and RIS go back to the setting).
- [x] `terminal_theme` presets (Solarized Dark and Light, Gruvbox Dark,
      Dracula, Nord) over the theme's `terminal.*` colours, `[colors]` over
      both; `terminal.selection_background` and `_foreground`. Fixed on the
      way: magenta and cyan were swapped, the dark theme's magenta was yellow,
      and the shipped `redactor.toml` overrode every terminal colour (so the
      light theme had a dark terminal, and presets couldn't apply).
- [x] `terminal_option_as_alt` on macOS: `none` by default, as in iTerm2,
      Ghostty, kitty and Terminal.app, so Option types `@`, `[` or `é` on the
      layouts that need it; `left`, `right` or `both` send Esc+key. Arrows
      keep their Alt either way. An Esc+key no longer types its Option
      character too. Shell command (Settings, for new tabs), copy-on-select
      and `terminal_word_delimiters` in Settings.
- [x] Settings in `--terminal` mode: Ctrl+, (Cmd+,) or the gear button show
      them in place of the terminals, the Terminal section first and without
      the editor's; Escape goes back.

## Phase 2: core terminal features (foot parity)

- [x] Cell attributes, kept in `Cell::attrs` (16 bits now) and `Cell::ul`
      (the underline colour), and drawn:
      - dim (SGR 2): the text halfway to its background;
      - italic (3), in the font's own Italic or Oblique face, else slanted;
        bold italic likewise; each glyph in its cell, like bold;
      - underline: single (4), double (21, `4:2`), curly (`4:3`), dotted
        (`4:4`) and dashed (`4:5`), in the underline colour (58, 59 off)
        or the text's;
      - strikethrough (9), overline (53), invisible (8), and blink (5, 6),
        hidden in the off half of a 600 ms blink.
      Each with its "off" code (22-29, 24, 55). A cell is still 32 bytes:
      a colour's kind is one byte now.
- [x] `?2026` synchronized output: what was on screen when a block began is
      drawn until it ends (or for at most 150 ms), so a redraw (Claude
      Code, Neovim) shows whole. DECRQM (`CSI ? n $ p`) answers for the
      modes we have (1 set, 2 reset, 0 unknown); programs ask it first.
- [x] Modes:
      - DECCKM `?1`: unmodified arrows, Home and End send `ESC O`;
      - mouse: `?1002` reports drags and `?1003` all motion, once a cell;
        Shift, Alt and Ctrl ride along in every report (4, 8, 16); side
        buttons are 8 and 9;
      - `?1004` focus: `CSI I` / `CSI O` when the terminal or its window
        gets or loses the keyboard;
      - `?1007` alternate scroll (on by default, as in foot and VTE): on the
        alternate screen without mouse reports, a wheel notch sends three
        arrows;
      - IRM (`CSI 4 h`): printing pushes the rest of the row right;
      - DECSTR (`CSI ! p`): soft reset of the modes, margins, pen,
        charsets and saved cursor; the screen stays.
      DECRQM answers for all of them; RIS resets them.
- [x] Tab stops: HTS (`ESC H`), TBC (`CSI g`, `CSI 3 g`), CHT and CBT
      (`CSI n I` / `Z`); every 8 columns at first, in new columns after a
      resize, and after RIS.
- [x] Replies:
      - XTVERSION (`CSI > q`): `Redactor <version>`; DA3 (`CSI = c`);
      - XTGETTCAP (`DCS + q`): `TN`, `Co`/`colors`, `RGB`, `Tc`, `Su`,
        `Smulx`, `Setulc`, `Ss`/`Se`, `Sync`, bracketed paste (`BE`, `BD`,
        `PS`, `PE`), `tsl`/`fsl`; 0 for the rest;
      - DECRQSS (`DCS $ q`): SGR (`m`), margins (`r`), cursor style
        (`SP q`), `"p`;
      - `CSI 14 t` and `CSI 16 t` with the real cell size (was a guessed
        8×16).
- [x] Colour queries: OSC 10/11/12 (text, background, cursor) and
      OSC 4 (palette), answered with the colours drawn, ended as asked (BEL
      or ST). Neovim and fish detect light or dark from them. Setting colours
      by OSC isn't supported yet.
- [x] OSC:
      - 7: the shell's directory; a new tab opens there (a local shell's
        only: another host's is ignored);
      - 52: programs (vim, tmux, one over ssh) put text on the clipboard or
        the primary selection, up to 4 MB of base64; reading it isn't
        allowed;
      - 133 prompt marks (A, C), kept on the row's first cell:
        Terminal: Go to Previous / Next Prompt (Ctrl+Shift+Up / Down) and
        Select Command Output (Ctrl+Shift+Alt+Up); without marks the keys
        go to the program;
      - 9 and 777;notify: a toast (clicking it shows the tab), and the
        window flashes when it isn't focused. ConEmu's `9;n;` (progress)
        is ignored;
      - title stack `CSI 22/23 t` (10 deep).
      Background tabs now read their shell every frame (they waited until
      drawn), so their titles and notifications keep up.
- [ ] OSC 8 hyperlinks: a link per cell (Cell is 32 bytes; needs a link
      table and an id in the cell).
- [x] Kitty keyboard protocol: `CSI > f u` push, `CSI < n u` pop,
      `CSI = f ; m u` set, `CSI ? u` query; the main and alternate screens
      keep their own flags (the alternate's start at 0 each time). All five
      flags:
      - 1 disambiguate: Ctrl, Alt or Super with a text key, and Esc, as
        `CSI code ; mods u` (Ctrl+I isn't Tab); Enter, Tab and Backspace
        alone as before, with a modifier as CSI u;
      - 2 event types: repeats (`:2`) and releases (`:3`);
      - 4 alternate keys: the shifted key (`97:65`);
      - 8 all keys as escape codes, the modifier keys and locks too;
      - 16 the key's text with it (`CSI 97 ; 1 ; 97 u`).
      An Option that isn't Alt (macOS) still types its characters.
- [ ] modifyOtherKeys (`CSI > 4 ; 2 m`, vim's): parsed and ignored.
- [x] Grapheme clusters: combining marks join the character before them
      (they were dropped), an emoji after a ZWJ joins the one before
      (👩‍💻), two regional indicators make a flag, and variation selectors
      and skin tones join too. Such a cell's rune is an id
      (`CLUSTER_BASE` + i) into a table of clusters kept once each, so Cell
      stays 32 bytes. A cluster is as many columns wide as its parts
      (foot's wcswidth way, what shells and editors count), drawn as one
      glyph; copying gives all of it; search and word selection see its
      first character.
- [ ] Unicode: a generated width table (regional indicators are 2 columns
      each today, wcwidth says 1), IME pre-edit (`SDL_EVENT_TEXT_EDITING`).
- [ ] Colour emoji: no emoji font is in the terminal's fallbacks, so emoji
      (one or a sequence) draw blank; CJK and text symbols draw.
- [x] Reflow on resize: the main screen's lines (scrollback included) are
      wrapped again at the new width, a wide character isn't split, and the
      cursor keeps its place in its line. The screen shows the last rows up
      to the cursor's; shrinking pushes the rest into the scrollback and
      growing brings them back. The alternate screen is cut, not wrapped (its
      program draws it again); the main screen behind it is reflowed. A
      resize drops the selection and runs the search again. Cost (Release,
      5000 rows of scrollback at 200 columns): about 7 ms a step when the
      width changes, 0.03 ms when only the height does.
- [ ] Visual or urgent bell (today it writes BEL to stderr).

## Phase 3: polish and performance

- [x] Scrolling moves rows, not cells: the screen reaches its rows through a
      row table, so a scroll, IL or DL rotates row numbers (it was a
      `memmove` of the whole screen per line), and a full scrollback reuses
      its oldest row. Streaming output (Release, 41 MB of mixed lines into
      160×50): 11 to 70 MB/s.
- [x] Damage tracking: the renderer already redraws only the 256px tiles
      whose draw commands changed, and caches shaped text. Building a full
      200×60 frame's commands takes 0.3 ms (Release; the
      `Terminal_Draw_200x60*` benchmarks, `unit_tests --benchmark=Terminal`),
      so a per-row command cache isn't worth it. What was slow: every cell
      checked every search match, 230 ms a frame searching for `e` with 3000
      rows of scrollback; each row now walks its own matches (0.45 ms).
- [ ] Read the pty off the frame loop (own thread or wake-ups).
- [ ] Draw box-drawing and block glyphs natively.
- [ ] Keyboard URL picker (foot's Ctrl+Shift+O), regex and Unicode-aware search
      (today it lowercases runes cast to `char`), scrollback piped to a pager.
- [ ] Sixel or kitty graphics.
- [ ] Restore tabs and their directories on restart; more than two split panes.

## Testing

Every fix gets a case in `tests/test_terminal.cpp`. Run `vttest` and
`esctest` by hand per phase and note the results here.

The pty tests read what the terminal sends through `od`; macOS's `od`
pads bytes with two spaces, so `_DumpInput` squeezes them (`tr -s ' '`).
That was why four of them always failed on macOS.
