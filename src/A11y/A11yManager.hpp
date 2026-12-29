#pragma once

// Ties the accessibility core to the running app: owns the platform bridge and
// the editor text interface, builds a fresh AccTree from each frame's layout,
// diffs it against the previous frame, and drives the AT. One per window.

#include "A11y/A11y.hpp"
#include "A11y/AccText.hpp"

struct Editor;
struct LayoutResult;
struct FocusManager;

struct A11yManager
{
  Box<A11yBridge> bridge;
  AccTree cur;
  AccTree prev;
  bool started = false;

  // The text interface points at whichever editor is active this frame.
  Box<AccCaretSource> caret;  // adapter over the active editor's cursors
  Box<AccText> text;
  Editor *text_editor = nullptr;  // which editor `text` currently wraps

  // Change tracking for explicit text/caret/diagnostic events.
  I64 last_caret_offset = -1;
  U64 last_text_revision = ~0ull;
  U64 editor_node = 0;
  UZ last_diag_count = 0;
  U64 last_diag_editor = 0;

  // Bring the bridge up for the current platform. Safe to call when no AT is
  // present (then the manager is inert and never blocks or crashes).
  void Init(std::string app_name);
  void Shutdown();
  bool Running() const { return started && bridge; }
  bool Active() const { return bridge && bridge->Active(); }

  // Build this frame's tree from the layout and sync it to the AT. `active_editor`
  // may be null (no document open). `window_title` names the top-level window.
  // `name_hints` (optional) maps an element hash to an accessible name — used to
  // label icon-only buttons from their tooltip text.
  void Update(LayoutResult &layout, FocusManager &focus, Editor *active_editor,
              const char *window_title,
              const std::unordered_map<U64, std::string> *name_hints = nullptr);

  // Process pending AT requests; call once per frame.
  void Pump() { if (bridge) bridge->Pump(); }

  // Speak a message out of band (diagnostics, status). politeness: 0 polite,
  // 1 assertive.
  void Announce(const std::string &msg, int politeness = 0);

  // IME composition: announce the composing (preedit) text as it changes, so a
  // screen reader follows what is being typed before it commits. Empty clears.
  std::string last_preedit;
  void Composition(const std::string &preedit);

  // Activations requested by an AT (Invoke / DoAction), as element hashes. The
  // app pops them at the start of a frame and applies each as a synthetic click,
  // so an AT "activate" runs the same path a mouse click would.
  std::vector<U64> pending_activations;
  bool TakeActivation(U64 *out);
  bool HasPendingActivation() const { return !pending_activations.empty(); }

private:
  void EnsureTextFor(Editor *ed);
};
