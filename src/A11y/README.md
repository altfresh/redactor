# Accessibility (`src/A11y`)

A built-from-scratch accessibility layer so screen readers can drive Redactor's
hand-drawn, immediate-mode UI: an accessibility tree rebuilt each frame and
diffed cheaply, a standards-shaped text interface over the editor, and a thin
platform backend per OS.

## Pieces

- **`A11y.hpp`** — the core types: `AccRole`, `AccState`, `AccRect`,
  `AccTextProvider`, `AccNode`, `AccEvent`, `AccTree`, and the abstract
  `A11yBridge`. Platform- and SDL-independent, so it unit-tests headless.
- **`AccTree.cpp`** — the tree (map of nodes keyed by a stable id) and
  `AccDiffTrees()`, which turns last frame → this frame into the add/remove/
  name/value/state/focus events a backend emits.
- **`AccText.{hpp,cpp}`** — the text interface in a flat character-offset model
  (lines joined by `\n`), backed by the editor's `Buffer` + an `AccCaretSource`.
  Line/word boundaries mirror the editor's own `Ctrl+Arrow` semantics, so AT
  navigation matches the editor.
- **`A11yManager.{hpp,cpp}`** — owns the bridge and the text interface, builds a
  fresh `AccTree` from each frame's `LayoutResult` + `FocusManager` + active
  `Editor`, diffs it, emits caret/text/diagnostic events, and pumps the backend.
  `A11yCreateForPlatform()` picks the backend.
- **`AtSpi.cpp`** — Linux backend over **libdbus** (no GLib/ATK). Registers on
  the a11y bus (`Socket.Embed`), serves Accessible / Application / Component /
  Text / Action + Properties / Introspectable, and emits object events. Built
  when `REDACTOR_A11Y_ATSPI` is defined (desktop Linux with libdbus).
- **`Uia.cpp`** — Windows backend (UI Automation): `IRawElementProviderSimple/
  Fragment/FragmentRoot`, `ITextProvider`/`ITextRangeProvider`, `IInvokeProvider`.
  Self-guarded by `_WIN32`.
- **`NsAccessibility.mm`** — macOS backend (NSAccessibility): an element tree with
  the parameterized text attributes VoiceOver reads. Self-guarded by `__APPLE__`,
  compiled separately (Objective-C++).

## Memory

Per `AGENTS.md` (issue #112): ownership uses `Box<T>` / `RefCnt<T>`, never std
smart pointers. STL containers are fine (as elsewhere in the codebase). The one
boundary exception is each platform's own refcounting model — COM `AddRef/Release`
on Windows, the Obj-C runtime on macOS — used as those platforms require.

## Status

- **Linux / AT-SPI — proven.** The real `redactor` binary, launched headless, is
  read and driven over the AT-SPI protocol Orca uses: the editor with its file
  content, current line, caret offset (read *and* set), word movement, and the
  surrounding UI controls. See `tests/a11y/`.
- **Windows / macOS — written to the same core, awaiting validation** on a
  machine with NVDA / VoiceOver. Each backend documents the small amount of
  host wiring its platform needs (WM_GETOBJECT hook; passing the NSView).

## Remaining integration (tracked)

- Route AT `Invoke`/`DoAction` to commands (the backends expose a `do_action`
  hook; the manager does not set it yet — read-path + keyboard focus already make
  the command palette reachable and announced).
- Announce LSP diagnostics is wired in `A11yManager::Update`; verify end-to-end
  with a live diagnostic.
- IME composition (`SDL_EVENT_TEXT_EDITING`) announce + live display.
- Name icon-only buttons (some surface as a generic "button").

## Test

`tests/a11y/run_atspi_test.sh` builds the standalone harness (core + AT-SPI over a
real `Buffer`), brings up a headless a11y bus (`tools/a11y/atspi_env.sh`), and runs
a scripted client (`tests/a11y/at_query.py`) that asserts the tree matches the
content.
