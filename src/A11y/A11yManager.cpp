#include "A11y/A11yManager.hpp"
#include "TextEngine/Editor.hpp"
#include "UI/Layout.hpp"
#include "UI/Focus.hpp"
#include "UI/Builder.hpp"
#include <vector>
#include <string>

// Fixed ids for the two synthetic roots. Real UI nodes use their element hash,
// which is a 64-bit FNV value — it will not collide with these.
static const U64 ACC_ROOT_ID = 1;    // Application
static const U64 ACC_WINDOW_ID = 2;  // top-level window

// Caret/selection adapter over the active editor's two cursors.
namespace {
struct EditorCaret : AccCaretSource
{
  Editor *ed = nullptr;
  BufferCurs Caret() const override { return ed->cursor_a; }
  BufferCurs Anchor() const override { return ed->cursor_b; }
  bool SetCaret(BufferCurs c) override { ed->cursor_a = c; ed->cursor_b = c; return true; }
  bool SetSelection(BufferCurs a, BufferCurs b) override
  {
    ed->cursor_b = a; ed->cursor_a = b; return true;
  }
};
} // namespace

// Called by a backend (on the main thread, during Pump) when an AT asks to
// activate a node. We queue the node's cookie (its element hash) to apply as a
// synthetic click next frame.
static bool A11yActionThunk(U64 node, U64 cookie, int action, void *ud)
{
  (void)node; (void)action;
  A11yManager *m = static_cast<A11yManager *>(ud);
  if (!m) return false;
  m->pending_activations.push_back(cookie);
  return true;
}

void A11yManager::Init(std::string app_name)
{
  bridge = A11yCreateForPlatform(std::move(app_name));
  started = (bool)bridge;
  if (bridge)
  {
    bridge->SetTree(&cur);
    bridge->SetActionHandler(&A11yActionThunk, this);
  }
}

bool A11yManager::TakeActivation(U64 *out)
{
  if (pending_activations.empty()) return false;
  if (out) *out = pending_activations.front();
  pending_activations.erase(pending_activations.begin());
  return true;
}

void A11yManager::Shutdown()
{
  if (bridge) bridge->Stop();
  bridge = Box<A11yBridge>();
  started = false;
}

void A11yManager::EnsureTextFor(Editor *ed)
{
  if (ed == text_editor && text) return;
  text_editor = ed;
  if (!ed) { text = Box<AccText>(); caret = Box<AccCaretSource>(); return; }
  Box<EditorCaret> ec = Box<EditorCaret>::Make();
  ec->ed = ed;
  caret = Box<AccCaretSource>(static_cast<AccCaretSource *>(ec.Release()));
  text = Box<AccText>::Make(&ed->buffer, caret.get());
  last_caret_offset = -1;        // force a caret event on the new document
  last_text_revision = ~0ull;
}

static U32 ButtonStates(FocusManager &focus, U64 hash)
{
  U32 s = ACC_FOCUSABLE | ACC_ENABLED | ACC_VISIBLE | ACC_SHOWING;
  if (focus.focused_element_hash == hash) s |= ACC_FOCUSED;
  return s;
}

// Make a readable name from an element id like "cmd_palette_open".
static std::string NameFromId(std::string_view id)
{
  std::string out;
  out.reserve(id.size());
  bool cap = true;
  for (char c : id)
  {
    if (c == '_' || c == '-' || c == '.') { out.push_back(' '); cap = true; }
    else if (cap) { out.push_back((char)toupper((unsigned char)c)); cap = false; }
    else out.push_back(c);
  }
  return out;
}

// An icon resource id like "img.icons.toggle_terminal" -> "Toggle Terminal":
// take the last dotted component and title-case it.
static std::string NameFromResource(std::string_view res)
{
  UZ dot = res.rfind('.');
  std::string_view tail = (dot == std::string_view::npos) ? res : res.substr(dot + 1);
  return NameFromId(tail);
}

void A11yManager::Update(LayoutResult &layout, FocusManager &focus,
                         Editor *active_editor, const char *window_title,
                         const std::unordered_map<U64, std::string> *name_hints)
{
  if (!Running()) return;

  EnsureTextFor(active_editor);

  cur.Clear();
  cur.root = ACC_ROOT_ID;

  AccNode app;
  app.id = ACC_ROOT_ID; app.parent = 0; app.role = AccRole::Application;
  app.name = "Redactor";
  app.states = ACC_ENABLED | ACC_VISIBLE | ACC_SHOWING;
  app.children = {ACC_WINDOW_ID};
  cur.nodes[ACC_ROOT_ID] = app;

  AccNode win;
  win.id = ACC_WINDOW_ID; win.parent = ACC_ROOT_ID; win.role = AccRole::Window;
  win.name = window_title ? window_title : "Redactor";
  win.states = ACC_ENABLED | ACC_VISIBLE | ACC_SHOWING | ACC_ACTIVE;
  cur.nodes[ACC_WINDOW_ID] = win;

  std::vector<U64> &win_children = cur.nodes[ACC_WINDOW_ID].children;

  // The editor document node (if a document is open).
  editor_node = 0;
  if (active_editor && text)
  {
    // Give it a stable id distinct from element hashes.
    editor_node = 3;
    AccNode ed;
    ed.id = editor_node; ed.parent = ACC_WINDOW_ID; ed.role = AccRole::MultilineText;
    ed.name = active_editor->file_target.filename.empty()
                  ? "untitled" : active_editor->file_target.filename;
    ed.states = ACC_EDITABLE | ACC_MULTILINE | ACC_FOCUSABLE | ACC_ENABLED |
                ACC_VISIBLE | ACC_SHOWING;
    ed.text = text.get();
    cur.nodes[editor_node] = ed;
    win_children.push_back(editor_node);
  }

  // Walk the laid-out elements and surface the interactive controls and text
  // runs the user can see, so the tree matches the visible UI.
  for (UZ i = 0; i < layout.count; i++)
  {
    LayoutResultObj *obj = &layout.results[i];
    UiBuilderElement *el = obj->element;
    if (!el || el->hash == 0) continue;
    if (el->hash == ACC_ROOT_ID || el->hash == ACC_WINDOW_ID || el->hash == 3) continue;
    if (el->id.starts_with("editor_")) continue;  // the editor is its own node

    FocusElement *fe = focus.Get(el->hash);
    bool interactive = fe && fe->interactive;
    bool is_text = (el->media_type == UiMediaType::TEXT ||
                    el->media_type == UiMediaType::WRAP_TEXT ||
                    el->media_type == UiMediaType::MARKDOWN) &&
                   !el->text.empty();

    if (!interactive && !is_text) continue;

    AccNode n;
    n.id = el->hash;
    n.parent = ACC_WINDOW_ID;
    n.bounds = {obj->rect.x, obj->rect.y, obj->rect.w, obj->rect.h};
    if (interactive)
    {
      n.role = AccRole::PushButton;
      // Name priority: a visible label, else the tooltip (icon buttons), else a
      // readable form of the element id, else its icon resource, else "button".
      std::string nm;
      if (!el->text.empty()) nm = std::string(el->text);
      if (nm.empty() && name_hints)
      {
        auto it = name_hints->find(el->hash);
        if (it != name_hints->end()) nm = it->second;
      }
      if (nm.empty() && !el->id.empty()) nm = NameFromId(el->id);
      if (nm.empty() && !el->resource.empty()) nm = NameFromResource(el->resource);
      if (nm.empty()) nm = "button";
      n.name = nm;
      n.states = ButtonStates(focus, el->hash);
      n.actions = {"activate"};
      n.action_cookie = el->hash;
    }
    else
    {
      n.role = AccRole::StaticText;
      n.name = std::string(el->text);
      n.states = ACC_ENABLED | ACC_VISIBLE | ACC_SHOWING;
    }
    // Avoid duplicates (an element hash should be unique per frame, but guard).
    if (cur.nodes.find(n.id) == cur.nodes.end())
    {
      cur.nodes[ACC_WINDOW_ID].children.push_back(n.id);
      cur.nodes[n.id] = n;
    }
  }

  // Focus: prefer the UI's focused element if we surfaced it, else the editor.
  if (focus.focused_element_hash && cur.Find(focus.focused_element_hash))
    cur.focused = focus.focused_element_hash;
  else if (editor_node)
    cur.focused = editor_node;
  else
    cur.focused = ACC_WINDOW_ID;
  if (AccNode *f = cur.Find(cur.focused)) f->states |= ACC_FOCUSED;

  // Diff the structural tree and emit the resulting events.
  std::vector<AccEvent> events;
  AccDiffTrees(prev, cur, events);

  // Explicit caret / text events for the editor (the diff does not cover these).
  if (editor_node && text)
  {
    U64 rev = active_editor->buffer.revision;
    if (rev != last_text_revision && last_text_revision != ~0ull)
      events.push_back({AccEventKind::TextInserted, editor_node, "", 0,
                        (I64)text->CharacterCount()});
    last_text_revision = rev;

    I64 off = text->CaretOffset();
    if (off != last_caret_offset)
    {
      events.push_back({AccEventKind::CaretMoved, editor_node, "", off, 0});
      last_caret_offset = off;
    }
  }

  bridge->Update(events);

  // Announce new diagnostics (hear a problem as it appears).
  if (active_editor)
  {
    const std::vector<LspDiagnostic> *diags = active_editor->GetDiagnostics();
    UZ count = diags ? diags->size() : 0;
    U64 ed_key = (U64)(uintptr_t)active_editor;
    if (diags && count > 0 && (count != last_diag_count || ed_key != last_diag_editor))
    {
      const LspDiagnostic &d = (*diags)[0];
      const char *sev = d.severity == 1 ? "error" : d.severity == 2 ? "warning" : "info";
      std::string msg = std::string(sev) + " on line " +
                        std::to_string(d.line_start + 1) + ": " + d.msg;
      if (count > 1) msg += "  (" + std::to_string(count) + " problems)";
      Announce(msg, 1);
    }
    last_diag_count = count;
    last_diag_editor = ed_key;
  }

  prev = cur;  // snapshot for next frame's diff
}

void A11yManager::Announce(const std::string &msg, int politeness)
{
  if (!bridge) return;
  std::vector<AccEvent> ev;
  ev.push_back({AccEventKind::Announcement, cur.root, msg, (I64)politeness, 0});
  bridge->Update(ev);
}

void A11yManager::Composition(const std::string &preedit)
{
  if (!Running()) return;
  if (preedit == last_preedit) return;
  last_preedit = preedit;
  if (!preedit.empty()) Announce("composing: " + preedit, 1);
}

// --- platform selection ------------------------------------------------------
Box<A11yBridge> A11yCreateForPlatform(std::string app_name)
{
#if defined(__APPLE__)
  return A11yCreateNsAccessibility(std::move(app_name));
#elif defined(_WIN32)
  return A11yCreateUia(std::move(app_name));
#elif defined(__linux__) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
  return A11yCreateAtSpi(std::move(app_name));
#else
  (void)app_name;
  return Box<A11yBridge>();
#endif
}
