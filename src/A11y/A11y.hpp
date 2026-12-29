#pragma once

// Redactor accessibility core.
//
// An "AccessKit-style" accessibility tree, built fresh each frame alongside the
// immediate-mode UI and diffed cheaply against the previous frame, plus a
// standards-shaped text interface over the editor. Platform backends (AT-SPI on
// Linux, UI Automation on Windows, NSAccessibility on macOS) consume this core
// through the A11yBridge interface; the core itself is platform- and
// SDL-independent so it can be unit-tested headless.
//
// Memory: per AGENTS.md this uses the custom RAII primitives (Box/RefCnt/Arena)
// for ownership, never std smart pointers. STL containers (vector, map) are
// fine and match the rest of the codebase (e.g. FocusManager).

#include "Basics/Types.hpp"
#include "Basics/Box.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>

// Roles mirror the common subset shared by AT-SPI, UIA and NSAccessibility.
// Each backend maps these to its own vocabulary.
enum class AccRole : U16
{
  Unknown = 0,
  Application,   // the app root
  Window,        // a top-level window / frame
  Panel,         // a non-interactive grouping container
  Group,
  ToolBar,
  StatusBar,
  MenuBar,
  Menu,
  MenuItem,
  PushButton,
  ToggleButton,
  CheckBox,
  RadioButton,
  List,
  ListItem,
  Tree,
  TreeItem,
  TabList,
  Tab,
  TabPanel,
  Label,         // a caption for another element
  StaticText,    // read-only text run
  Entry,         // single-line editable text field
  MultilineText, // the code editor / a multi-line document (TEXT + EDITABLE)
  Document,
  ScrollBar,
  Separator,
  Link,
  Image,
  Table,
  TableRow,
  TableCell,
  ComboBox,
  Dialog,        // modal / popup (command palette, pickers)
  Heading,
};

// State bit flags. A node's `states` is an OR of these.
enum AccState : U32
{
  ACC_FOCUSABLE  = 1u << 0,
  ACC_FOCUSED    = 1u << 1,
  ACC_SELECTABLE = 1u << 2,
  ACC_SELECTED   = 1u << 3,
  ACC_EDITABLE   = 1u << 4,
  ACC_MULTILINE  = 1u << 5,
  ACC_READONLY   = 1u << 6,
  ACC_ENABLED    = 1u << 7,
  ACC_VISIBLE    = 1u << 8,
  ACC_SHOWING    = 1u << 9,   // on-screen (not scrolled/clipped away)
  ACC_EXPANDABLE = 1u << 10,
  ACC_EXPANDED   = 1u << 11,
  ACC_CHECKED    = 1u << 12,
  ACC_HASPOPUP   = 1u << 13,
  ACC_ACTIVE     = 1u << 14,  // the active window
  ACC_MODAL      = 1u << 15,
};

struct AccRect
{
  F32 x = 0, y = 0, w = 0, h = 0;
  bool Empty() const { return w <= 0 || h <= 0; }
};

// The standards-shaped text interface, in a flat character-offset model (lines
// joined by '\n'), which is what AT-SPI Text, UIA TextPattern and
// NSAccessibility all expect. Backed by the editor's Buffer + a caret source;
// see AccText.hpp.
struct AccTextProvider
{
  enum Granularity { GRAN_CHAR, GRAN_WORD, GRAN_LINE, GRAN_PARAGRAPH };

  virtual ~AccTextProvider() {}

  virtual I64  CharacterCount() const = 0;
  // Text for the half-open character range [start, end). Clamped to bounds.
  virtual std::string GetText(I64 start, I64 end) const = 0;

  virtual I64  CaretOffset() const = 0;
  virtual bool SetCaretOffset(I64 offset) = 0;

  // selection range; start == end means no selection (just the caret).
  virtual void GetSelection(I64 *start, I64 *end) const = 0;
  virtual bool SetSelection(I64 start, I64 end) = 0;

  virtual I64  LineCount() const = 0;
  virtual I64  LineAtOffset(I64 offset) const = 0;  // which line a char offset is on
  virtual I64  OffsetAtLine(I64 line) const = 0;    // first char offset of a line
  virtual void LineRange(I64 line, I64 *start, I64 *end) const = 0;

  // The [start,end) run of the given granularity that contains `offset`
  // (char/word/line/paragraph). The substring is fetched with GetText.
  virtual void RangeAtOffset(I64 offset, Granularity g, I64 *start, I64 *end) const = 0;

  // Bounding box (window-relative, layout units) of a character range, for
  // AT "where is the caret" queries. Empty if not computable.
  virtual AccRect RangeExtents(I64 start, I64 end) const { (void)start; (void)end; return {}; }
};

// One accessible object. Owned by AccTree (value type in a map keyed by id).
struct AccNode
{
  U64 id = 0;         // stable identity across frames (the UI element's hash)
  U64 parent = 0;     // 0 for the root
  AccRole role = AccRole::Unknown;
  U32 states = 0;
  std::string name;        // the accessible name (what a screen reader says)
  std::string value;       // current value, for value-bearing controls
  std::string description;
  AccRect bounds;          // window-relative, layout units
  std::vector<U64> children;  // in reading order

  // Non-owning: the text interface for an editable/text node. Valid for the
  // frame it is set on; the owner (A11yManager / integration) keeps it alive.
  AccTextProvider *text = nullptr;

  // Actions the node exposes (e.g. "activate", "expand"). The backend maps
  // index -> DoAction. `action_cookie` lets the integration route the action
  // (e.g. a command id) without the backend knowing about commands.
  std::vector<std::string> actions;
  U64 action_cookie = 0;
};

enum class AccEventKind : U16
{
  TreeReset,        // the whole tree changed; backend should re-read it
  NodeAdded,
  NodeRemoved,
  NameChanged,
  ValueChanged,
  DescriptionChanged,
  StateChanged,     // i0 = AccState bit, i1 = new value (0/1)
  BoundsChanged,
  FocusChanged,     // node gained focus
  CaretMoved,       // i0 = new caret offset
  TextInserted,     // i0 = offset, i1 = length
  TextRemoved,      // i0 = offset, i1 = length
  SelectionChanged,
  Announcement,     // text = message, i0 = politeness (0 polite, 1 assertive)
};

struct AccEvent
{
  AccEventKind kind;
  U64 node = 0;
  std::string text;   // name / value / announcement payload
  I64 i0 = 0;
  I64 i1 = 0;
};

// The accessibility tree for one window. Built each frame via Begin/Add/Commit;
// Commit diffs against the previous frame and produces the event list a backend
// needs to keep the platform AT in sync.
struct AccTree
{
  std::unordered_map<U64, AccNode> nodes;
  U64 root = 0;
  U64 focused = 0;

  void Clear();
  AccNode *Find(U64 id);
  const AccNode *Find(U64 id) const;
  I64 IndexInParent(U64 id) const;  // -1 if root/unknown

  // Depth-first walk from the root (for backends that enumerate the whole tree).
  // Calls fn(node) in reading order.
  template <class F> void Walk(F fn) const { WalkFrom(root, fn); }
  template <class F> void WalkFrom(U64 id, F fn) const
  {
    const AccNode *n = Find(id);
    if (!n) return;
    fn(*n);
    for (U64 c : n->children) WalkFrom(c, fn);
  }
};

// Diffs `prev` -> `cur`, appending the events a backend should emit to `out`.
// Covers add/remove, name/value/description/state/bounds changes, and focus
// moves. Text/caret/selection events are emitted explicitly by the integration
// (it knows the editor revision) rather than diffed here.
void AccDiffTrees(const AccTree &prev, const AccTree &cur, std::vector<AccEvent> &out);

// Platform backend. One per window. The core calls ApplyTree/Emit/Pump; the
// backend answers AT queries by reading the AccTree it was given.
struct A11yBridge
{
  virtual ~A11yBridge() {}

  // Connect to the platform AT. Returns false if unavailable (then the app runs
  // with no accessibility, which must never crash or block).
  virtual bool Start() = 0;
  virtual void Stop() = 0;

  // The backend keeps a reference to this tree; it is updated in place by the
  // manager between Pump() calls. Called once after Start().
  virtual void SetTree(AccTree *tree) = 0;

  // A new frame's tree is live; `events` describes what changed.
  virtual void Update(const std::vector<AccEvent> &events) = 0;

  // Process pending AT requests without blocking. Called once per frame.
  virtual void Pump() = 0;

  // Whether an assistive technology is actually listening (so the app can skip
  // building the tree when nobody is).
  virtual bool Active() const = 0;

  // Install the handler a backend calls when an AT asks to perform a node's
  // action (AT-SPI DoAction, UIA Invoke, NSAccessibility press). The handler
  // gets the node id, its action_cookie, and the action index, plus `ud`.
  // Default: no handler installed.
  virtual void SetActionHandler(bool (*fn)(U64 node, U64 cookie, int action, void *ud),
                                void *ud)
  {
    (void)fn; (void)ud;
  }
};

// Create a platform accessibility backend. Each returns an empty Box if its
// platform's AT is unavailable (or when built for another OS). `app_name` is the
// application name screen readers announce. Defined in AtSpi.cpp / Uia.cpp /
// NsAccessibility.mm respectively.
Box<A11yBridge> A11yCreateAtSpi(std::string app_name);           // Linux (AT-SPI)
Box<A11yBridge> A11yCreateUia(std::string app_name);             // Windows (UI Automation)
Box<A11yBridge> A11yCreateNsAccessibility(std::string app_name); // macOS (NSAccessibility)

// Create the backend for the current platform (AT-SPI/UIA/NSAccessibility),
// or an empty Box if none is available. Defined in A11yManager.cpp.
Box<A11yBridge> A11yCreateForPlatform(std::string app_name);
