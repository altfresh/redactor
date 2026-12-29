# Job: E-ink mode for Redactor (render-on-demand + paper display profile)

**Status:** prototype landed — `--render-on-demand` and an `--eink` display profile,
both behind flags, Linux defaults off.
**Owner surface:** the whole app render loop + theme + (eventually) a display-driver shim.

## The goal, at full size

Make Redactor genuinely pleasant to use on an e-ink panel — a reMarkable, a Boox,
or a desktop e-ink monitor (Dasung Paperlike) — so you can read and write code in
sunlight, with no backlight and near-zero eye strain, on a device whose battery
lasts days. Nobody ships a native, from-scratch code editor that does this well.

The accessibility layer (PR #664) and this job are two halves of the same idea:
Redactor on devices that aren't a glossy 60 Hz LCD — a screen reader, or a sheet
of electronic paper.

## Why it doesn't work today

Redactor is an immediate-mode UI: every loop tick rebuilds the frame and calls
`SDL_RenderPresent`, vsync-capped at ~60 fps, whether or not anything changed
(`RedactorApp::Iterate` → `RedactorWindow::Frame` → present). There is no
render-on-demand, no dirty tracking, no damage rectangles. On e-ink that means a
continuous full-panel refresh: constant flashing (full-refresh mode) or heavy
ghosting (partial-refresh), and the battery drains as if it were an LCD.

Three things fight e-ink:

1. **The continuous present loop** — the big one.
2. **Idle animations** — eased smooth scrolling (`Editor.cpp`:
   `view.scroll += (target_scroll - view.scroll)/2`), the blinking caret, hover
   effects. Each is a stream of tiny per-frame changes, the worst case for e-ink.
3. **Color on grayscale** — the default dark theme (`#0d1017`) maps to mostly-black
   (heavy ink, weak contrast). A light/high-contrast theme is the right base and
   partly exists already (`Theme.cpp` has a dark→light gray mapping).

## How it's measured (real use, not synthetic)

- **Presents while idle = 0.** The panel holds its last image at zero refresh when
  you stop interacting. (Unit test asserts this; see below.)
- **Input-to-ink latency** within one e-ink refresh cycle for typing (partial/A2
  refresh), i.e. no worse than the panel's own floor.
- **No ghost build-up** over a long editing session — a periodic full refresh
  clears it, triggered deliberately, not every frame.
- **Idle CPU** collapses. Measured on the real Linux binary, headless software
  renderer: **95.4% → 2.6%** over a 5 s idle window (≈37×). On a GPU the absolute
  numbers differ, but the present stream still goes from 60 fps to 0.
- **Legible on grayscale** — the paper theme passes WCAG AA contrast when the
  panel is treated as 16-level grayscale.

## What the prototype already does (this change)

Opt-in, Linux default **off** — the loop is byte-for-byte unchanged unless enabled.

- **Flag:** `--render-on-demand[=SETTLE_MS]` (CLI) or `REDACTOR_RENDER_ON_DEMAND=1`
  (env). `SETTLE_MS` is how long to keep drawing after the last wake (default 750).
- **Gate:** `RedactorApp::Iterate` presents a frame only when `WantsFrameNow()`:
  inside the settle window after a wake, or while a window is still animating
  (`RedactorWindow::WantsContinuousFrame` — smooth scroll easing, or a visible
  toast). Otherwise it `SDL_Delay(render_idle_poll_ms)` (16 ms) and presents
  nothing.
- **Wakes** (`RequestFrame`, which extends the settle window) fire on: every SDL
  event (`HandleEvent`), anything delivered through `main_inbox` (LLM output,
  async jobs, Claude bridge), file-tree changes (`FilesChanged`), toasts, and new
  windows (so the first frame always paints).
- **Accessibility stays live while idle.** The a11y layer's `Pump()` ran inside
  `Frame()`; when idle frames are skipped it would stall AT input. The idle branch
  now pumps each window's a11y bridge, and a queued AT "activate"
  (`HasPendingActivation`) wakes the renderer so the synthetic click applies on
  the next tick. Screen-reader use keeps working with the screen asleep.
- **Observability:** `RedactorApp::frames_drawn` counts ticks that actually drew.
- **Tests:** `tests/test_app_render_on_demand.cpp` — default mode draws every tick;
  render-on-demand quiesces to **zero** draws when idle, wakes on a keypress, and
  quiesces again.

### The e-ink display profile (this change)

`--eink` (or `REDACTOR_EINK=1`) turns on render-on-demand **and** a paper display
profile, applied over the loaded config for this run only (nothing is written back):

- **Paper theme** — forces the light theme (`UiTheme::LIGHT`); the existing
  dark→light gray ramp in `Theme.cpp` maps every color to a light-background
  variant. Verified readable at 16-level grayscale.
- **Reduce-motion** — a new UI global (`SetReduceMotion`/`ReduceMotion`, beside
  `SetUiTheme`). Smooth-scroll easing in `Editor.cpp` snaps to its target instead,
  so a scroll is one clean redraw, not an eased sequence of partial refreshes.
- **No blinking cursor** — forces `terminal_cursor_blink` off (the code-editor
  caret never blinked).
- **Grayscale syntax** — remaps the syntax scopes to a gray ramp chosen for
  darkness separation (comments lightest/receding, keywords and identifiers
  darkest, strings/numbers/punctuation distinct mids), so tokens stay readable on
  a 16-level panel where hue is lost.

### Try it (Linux)

```bash
cmake --build build --target redactor
./build/redactor --render-on-demand yourfile.c      # idle = no presents
REDACTOR_RENDER_ON_DEMAND=1 ./build/redactor         # same, via env
./build/redactor --eink yourfile.c                   # + paper theme, snap scroll
REDACTOR_EINK=1 ./build/redactor                      # same, via env
```

## What's left to reach the bar (the real job)

1. **Async-repaint gaps — done.** `LspService::Update()` and `DapService::Update()`
   now return whether they applied a UI-visible change this tick (a published
   diagnostic / completion / hover result; a debugger stop, step or watch value),
   threaded up from `LspClient::Update()` / `DapClient::Update()` and the remote
   DAP reply drain. `PumpServices` calls `RequestFrame()` when either reports work,
   so a result landing after the editor has gone idle still repaints. The DAP
   remote State poll fires every tick, so it counts as work only when the stopped
   state actually moves — otherwise render-on-demand could never idle during a
   remote debug session. Covered by `test_app_lsp_update_signals_work`.
2. **E-ink display profile** — `--eink` landed: paper theme, snap scrolling,
   no blink, **grayscale syntax by darkness** (comments lightest/receding,
   code darkest, strings/numbers/punctuation distinct mids — see the gray palette
   in the constructor), and **weight/shape as a second axis** (below). Remaining
   within the profile:
   - **Weight/shape as a second axis — done.** `HighlightStyle` now carries
     `bold`/`italic`; a run's weight is packed into the segmenter's U64 cell
     alongside its color (`SegStyleBits`), so it survives RLE merging, and
     `TxtDrawSeg` picks a `font.code.bold` / `.italic` / `.bold_italic` face
     (the font's own face next to it, else faux). Both the tree-sitter and
     LSP-semantic paths honour it. `--eink` sets keywords/types/tags bold and
     comments/strings/doc-emphasis italic, so classes separate by weight as well
     as darkness. The capability is theme-agnostic: a `[styles]` table in
     `redactor.toml` marks any scope (`"editor.scope.keyword" = "bold"`,
     `"editor.scope.comment" = "italic"`, `"bold italic"`, or `"regular"`), so any
     theme — not just `--eink` — gets real bold/italic syntax. Covered by
     `test_editor_segment_weight_and_shape`, `test_config_scope_styles`, and the
     `--eink` style assertions in `test_app_eink_profile`.
   - Any remaining fades/hover shimmer → off under reduce-motion.
   - Coalesce updates to whole-line / whole-region rectangles.
3. **Refresh-mode control** (device-specific, the part that needs real hardware):
   partial/A2 refresh while typing, a deliberate **full refresh** on a cadence or
   on big changes to clear ghosting. The API differs per controller
   (reMarkable `rm2fb` / EPDC ioctls, Boox SDK, Dasung modes) — pick one target
   device first.
4. **Validate on a real panel** — latency, ghosting, contrast, battery — and tune
   the settle window and refresh cadence to it.

## Where it lives

- Loop + flag + gate: `src/Redactor/RedactorApp_Loop.cpp`,
  `src/Redactor/RedactorApp.{hpp,cpp}`.
- Per-window animation check: `src/Redactor/RedactorWindow.{hpp,cpp}`.
- Theme base: `src/UI/Theme.cpp` (dark→light mapping already present).
- Weight/shape: `HighlightStyle`/`SegStyleBits` in `src/Ext/HighlightScopes.{hpp,cpp}`,
  packed through `src/Ext/Treesitter.cpp` and the semantic path in
  `src/TextEngine/Editor.cpp`, drawn in `src/TextEngine/TextEngine.cpp`
  (`TxtDrawSeg`), font variants in `src/Redactor/RedactorWindow.cpp`, e-ink
  assignment in `src/Redactor/RedactorApp.cpp`, `[styles]` config parse/apply in
  `src/Redactor/Config.cpp`.
- Tests: `tests/test_app_render_on_demand.cpp`, `tests/test_editor.cpp`.

## Hardest part

Inverting the immediate-mode assumption without missing a repaint. Immediate-mode
UIs don't track "what changed," so correctness means making *every* real source of
visible change wake the renderer — input, animation, and each async producer — with
no silent gap. The prototype covers input, animation, and inbox-routed async; the
remaining direct-state async producers (LSP/DAP) are the known edge to close, and
they're enumerable.
