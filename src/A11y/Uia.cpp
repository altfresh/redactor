// Windows UI Automation (UIA) accessibility backend.
//
// Link against: uiautomationcore.lib ole32.lib   (oleaut32.lib is pulled in by
// the Windows SDK import libs for the BSTR/SAFEARRAY helpers used here).
//
// It exposes the app's AccTree to UIA clients (NVDA, Narrator, JAWS) as a
// provider fragment tree served from the app's top-level HWND. Each AccNode is
// an IRawElementProviderSimple (+ Fragment, + FragmentRoot for the root). Text
// nodes additionally serve ITextProvider / ITextProvider2 + ITextRangeProvider
// over AccTextProvider; nodes with actions serve IInvokeProvider. Change
// notifications are pushed with the UiaRaise* family.
//
// Mirrors AtSpi.cpp: a role map (RoleToUia, cf. RoleToAtspi), a state map
// (into UIA boolean properties), a text wiring over AccTextProvider, an action
// hook (do_action / do_action_ud, wired identically to the AT-SPI backend), and
// an event emitter (EmitEvent, cf. AtSpi's EmitEvent) driven from Update().
//
// Only built on Windows (_WIN32); elsewhere A11yCreateUia returns an empty Box.
//
// ---------------------------------------------------------------------------
// INTEGRATION / WndProc wiring (must be done by the app, see notes below):
//
//   1. On WM_GETOBJECT, the window's WndProc must hand UIA the root provider:
//
//        // forward-declared in the WndProc's translation unit (Windows-only).
//        // Note the extern "C" linkage, which must match this .cpp:
//        extern "C" bool A11yUiaHandleWmGetObject(A11yBridge *bridge, void *hwnd,
//                                                 unsigned long long wParam,
//                                                 long long lParam, long long *out);
//        ...
//        case WM_GETOBJECT: {
//          long long res = 0;
//          if (A11yUiaHandleWmGetObject(a11y_bridge, hwnd,
//                                       (unsigned long long)wParam,
//                                       (long long)lParam, &res))
//            return (LRESULT)res;
//          break;  // fall through to DefWindowProc for non-UIA object ids
//        }
//
//      The first WM_GETOBJECT also records the HWND on the bridge, so a separate
//      SetHostWindow() call is optional. If the integration knows the HWND
//      earlier (e.g. to raise events before any client connects) it may call
//      A11yUiaSetHostWindow(bridge, hwnd) at window-create time (also extern "C";
//      forward-declare: extern "C" void A11yUiaSetHostWindow(A11yBridge*, void*)).
//
//   2. SDL note: SDL swallows WM_GETOBJECT by default. The app must install a
//      Windows message hook (SDL_SetWindowsMessageHook / SDL_AddEventWatch with
//      the raw MSG, depending on SDL version) and handle WM_GETOBJECT there, or
//      subclass the HWND, routing to A11yUiaHandleWmGetObject.
// ---------------------------------------------------------------------------

#include "A11y/A11y.hpp"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <oleauto.h>
#include <uiautomation.h>

#include <string>
#include <vector>
#include <unordered_map>

namespace {

// ---- small helpers ----------------------------------------------------------

std::wstring Widen(const std::string &s)
{
  if (s.empty()) return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  if (n <= 0) return std::wstring();
  std::wstring w;
  w.resize((size_t)n);
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
  return w;
}

BSTR BstrFromUtf8(const std::string &s)
{
  std::wstring w = Widen(s);
  return SysAllocStringLen(w.empty() ? L"" : w.data(), (UINT)w.size());
}

I64 Clamp64(I64 v, I64 lo, I64 hi) { return v < lo ? lo : (v > hi ? hi : v); }

// AccRole -> UIA control type id. Mirrors RoleToAtspi.
long RoleToUia(AccRole r)
{
  switch (r)
  {
    case AccRole::Application:   return UIA_WindowControlTypeId;   // app root frame
    case AccRole::Window:        return UIA_WindowControlTypeId;
    case AccRole::Panel:         return UIA_PaneControlTypeId;
    case AccRole::Group:         return UIA_GroupControlTypeId;
    case AccRole::ToolBar:       return UIA_ToolBarControlTypeId;
    case AccRole::StatusBar:     return UIA_StatusBarControlTypeId;
    case AccRole::MenuBar:       return UIA_MenuBarControlTypeId;
    case AccRole::Menu:          return UIA_MenuControlTypeId;
    case AccRole::MenuItem:      return UIA_MenuItemControlTypeId;
    case AccRole::PushButton:    return UIA_ButtonControlTypeId;
    case AccRole::ToggleButton:  return UIA_ButtonControlTypeId;   // + Toggle pattern
    case AccRole::CheckBox:      return UIA_CheckBoxControlTypeId;
    case AccRole::RadioButton:   return UIA_RadioButtonControlTypeId;
    case AccRole::List:          return UIA_ListControlTypeId;
    case AccRole::ListItem:      return UIA_ListItemControlTypeId;
    case AccRole::Tree:          return UIA_TreeControlTypeId;
    case AccRole::TreeItem:      return UIA_TreeItemControlTypeId;
    case AccRole::TabList:       return UIA_TabControlTypeId;
    case AccRole::Tab:           return UIA_TabItemControlTypeId;
    case AccRole::TabPanel:      return UIA_PaneControlTypeId;
    case AccRole::Label:         return UIA_TextControlTypeId;
    case AccRole::StaticText:    return UIA_TextControlTypeId;
    case AccRole::Entry:         return UIA_EditControlTypeId;
    case AccRole::MultilineText: return UIA_EditControlTypeId;     // editor: edit + multiline
    case AccRole::Document:      return UIA_DocumentControlTypeId;
    case AccRole::ScrollBar:     return UIA_ScrollBarControlTypeId;
    case AccRole::Separator:     return UIA_SeparatorControlTypeId;
    case AccRole::Link:          return UIA_HyperlinkControlTypeId;
    case AccRole::Image:         return UIA_ImageControlTypeId;
    case AccRole::Table:         return UIA_TableControlTypeId;
    case AccRole::TableRow:      return UIA_PaneControlTypeId;     // no row control type
    case AccRole::TableCell:     return UIA_DataItemControlTypeId;
    case AccRole::ComboBox:      return UIA_ComboBoxControlTypeId;
    case AccRole::Dialog:        return UIA_WindowControlTypeId;
    case AccRole::Heading:       return UIA_TextControlTypeId;     // + HeadingLevel if known
    default:                     return UIA_CustomControlTypeId;
  }
}

// TextUnit -> AccTextProvider granularity. (TextUnit_Document is handled
// specially by callers; Page/Format fall back to Line/Character.)
AccTextProvider::Granularity GranForUnit(enum TextUnit u)
{
  switch (u)
  {
    case TextUnit_Word:      return AccTextProvider::GRAN_WORD;
    case TextUnit_Line:      return AccTextProvider::GRAN_LINE;
    case TextUnit_Page:      return AccTextProvider::GRAN_LINE;
    case TextUnit_Paragraph: return AccTextProvider::GRAN_PARAGRAPH;
    default:                 return AccTextProvider::GRAN_CHAR;  // Character, Format
  }
}

struct UiaBridge;
struct NodeProvider;

// Factory for text ranges, defined after TextRangeProvider so NodeProvider's
// inline text-pattern methods can build ranges without a forward ordering mess.
ITextRangeProvider *NewTextRange(NodeProvider *owner, I64 start, I64 end);

// ===========================================================================
// UiaBridge : the A11yBridge implementation.
// ===========================================================================
struct UiaBridge : A11yBridge
{
  std::string app_name;
  AccTree *tree = nullptr;
  HWND hwnd = nullptr;                                 // the host top-level window
  std::unordered_map<U64, NodeProvider *> providers;   // id -> provider (owning 1 ref)

  // Action callback, wired by the integration exactly like the AT-SPI backend.
  bool (*do_action)(U64 node, U64 cookie, int action, void *ud) = nullptr;
  void *do_action_ud = nullptr;

  explicit UiaBridge(std::string name) : app_name(std::move(name)) {}
  ~UiaBridge() override { Stop(); }

  // ---- A11yBridge ----------------------------------------------------------
  bool Start() override
  {
    // UIA is always available on Windows; there is no registry to connect to up
    // front. The provider simply answers WM_GETOBJECT once a client probes the
    // window, so there is nothing to do here but say "yes".
    return true;
  }

  void Stop() override
  {
    // Ask UIA to drop any references it holds to our providers, then release
    // our own owning references. Providers a client still holds survive (COM
    // refcount) but are detached (bridge == nullptr) and answer defunct.
    UiaDisconnectAllProviders();
    DetachAndReleaseProviders();
    tree = nullptr;
  }

  void SetTree(AccTree *t) override { tree = t; }

  void Update(const std::vector<AccEvent> &events) override
  {
    if (!UiaClientsAreListening()) return;   // nobody to tell; skip the work
    for (const AccEvent &e : events) EmitEvent(e);
  }

  // UIA is pull (clients query providers) + push (we raise events). There is no
  // per-bridge message queue to drain, so Pump is a no-op on Windows.
  void Pump() override {}

  bool Active() const override { return UiaClientsAreListening() != FALSE; }

  void SetActionHandler(bool (*fn)(U64, U64, int, void *), void *ud) override
  {
    do_action = fn;
    do_action_ud = ud;
  }

  // ---- provider cache ------------------------------------------------------
  // Returns a borrowed pointer (the map owns one reference). Providers persist
  // for the life of the bridge so UIA client references stay valid across the
  // per-frame tree rebuild; a provider whose node has gone answers defunct.
  NodeProvider *ProviderForId(U64 id);         // defined after NodeProvider
  IRawElementProviderSimple *RootSimple();     // defined after NodeProvider

  void DetachAndReleaseProviders();            // defined after NodeProvider

  // ---- event emission (cf. AtSpi::EmitEvent) -------------------------------
  void EmitEvent(const AccEvent &e);           // defined after NodeProvider

  // Window-client origin in screen pixels (for bounds conversion).
  void ClientOrigin(long *ox, long *oy) const
  {
    POINT p{0, 0};
    if (hwnd) ClientToScreen(hwnd, &p);
    *ox = p.x; *oy = p.y;
  }
};

// ===========================================================================
// NodeProvider : one AccNode, as a UIA provider implementing every interface
// we might serve. Pattern availability is gated in GetPatternProvider and the
// Is*PatternAvailable properties, so QueryInterface may always succeed.
// ===========================================================================
struct NodeProvider : IRawElementProviderSimple,
                      IRawElementProviderFragment,
                      IRawElementProviderFragmentRoot,
                      IInvokeProvider,
                      ITextProvider2
{
  UiaBridge *bridge;
  U64 id;
  LONG ref = 1;

  NodeProvider(UiaBridge *b, U64 nid) : bridge(b), id(nid) {}
  virtual ~NodeProvider() {}

  bool IsRoot() const { return bridge && bridge->tree && id == bridge->tree->root; }
  const AccNode *Node() const
  {
    return (bridge && bridge->tree) ? bridge->tree->Find(id) : nullptr;
  }
  AccTextProvider *Text() const
  {
    const AccNode *n = Node();
    return n ? n->text : nullptr;
  }

  // ---- IUnknown ------------------------------------------------------------
  // One set of IUnknown methods overrides every base (identical signatures).
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
  {
    if (!ppv) return E_POINTER;
    if (riid == __uuidof(IUnknown) ||
        riid == __uuidof(IRawElementProviderSimple))
      *ppv = static_cast<IRawElementProviderSimple *>(this);
    else if (riid == __uuidof(IRawElementProviderFragment))
      *ppv = static_cast<IRawElementProviderFragment *>(this);
    else if (riid == __uuidof(IRawElementProviderFragmentRoot))
      *ppv = static_cast<IRawElementProviderFragmentRoot *>(this);
    else if (riid == __uuidof(IInvokeProvider))
      *ppv = static_cast<IInvokeProvider *>(this);
    else if (riid == __uuidof(ITextProvider))
      *ppv = static_cast<ITextProvider *>(this);
    else if (riid == __uuidof(ITextProvider2))
      *ppv = static_cast<ITextProvider2 *>(this);
    else { *ppv = nullptr; return E_NOINTERFACE; }
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&ref); }
  ULONG STDMETHODCALLTYPE Release() override
  {
    LONG r = InterlockedDecrement(&ref);
    if (r == 0) delete this;
    return (ULONG)r;
  }

  // ---- IRawElementProviderSimple -------------------------------------------
  HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions *opts) override
  {
    if (!opts) return E_POINTER;
    *opts = ProviderOptions_ServerSideProvider;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID pattern, IUnknown **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    const AccNode *n = Node();
    if (!n) return S_OK;
    if (pattern == UIA_InvokePatternId && !n->actions.empty())
      *ret = static_cast<IInvokeProvider *>(this);
    else if (pattern == UIA_TextPatternId && n->text)
      *ret = static_cast<ITextProvider *>(this);
    else if (pattern == UIA_TextPattern2Id && n->text)
      *ret = static_cast<ITextProvider2 *>(this);
    if (*ret) AddRef();
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID prop, VARIANT *v) override
  {
    if (!v) return E_POINTER;
    VariantInit(v);  // VT_EMPTY => "no value" to UIA
    const AccNode *n = Node();
    if (!n) return S_OK;

    auto boolVal = [&](bool b) { v->vt = VT_BOOL; v->boolVal = b ? VARIANT_TRUE : VARIANT_FALSE; };

    switch (prop)
    {
      case UIA_ControlTypePropertyId:
        v->vt = VT_I4; v->lVal = RoleToUia(n->role); break;
      case UIA_NamePropertyId:
        v->vt = VT_BSTR; v->bstrVal = BstrFromUtf8(n->name); break;
      case UIA_HelpTextPropertyId:
        v->vt = VT_BSTR; v->bstrVal = BstrFromUtf8(n->description); break;
      case UIA_AutomationIdPropertyId:
        // Stable per-node id so UIA can correlate across frames.
        v->vt = VT_BSTR; v->bstrVal = BstrFromUtf8(std::to_string(n->id)); break;
      case UIA_ValueValuePropertyId:
        v->vt = VT_BSTR; v->bstrVal = BstrFromUtf8(n->value); break;
      case UIA_ProviderDescriptionPropertyId:
        v->vt = VT_BSTR; v->bstrVal = BstrFromUtf8("Redactor UIA provider"); break;
      case UIA_IsEnabledPropertyId:           boolVal((n->states & ACC_ENABLED) != 0); break;
      case UIA_HasKeyboardFocusPropertyId:    boolVal((n->states & ACC_FOCUSED) != 0); break;
      case UIA_IsKeyboardFocusablePropertyId: boolVal((n->states & ACC_FOCUSABLE) != 0); break;
      case UIA_IsOffscreenPropertyId:         boolVal((n->states & ACC_SHOWING) == 0); break;
      case UIA_IsContentElementPropertyId:    boolVal(true); break;
      case UIA_IsControlElementPropertyId:    boolVal(true); break;
      case UIA_IsPasswordPropertyId:          boolVal(false); break;
      case UIA_ValueIsReadOnlyPropertyId:     boolVal((n->states & ACC_READONLY) != 0); break;
      case UIA_IsTextPatternAvailablePropertyId:   boolVal(n->text != nullptr); break;
      case UIA_IsInvokePatternAvailablePropertyId: boolVal(!n->actions.empty()); break;
      default: break;  // leave VT_EMPTY
    }
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    // Only the fragment root is hosted by the HWND; inner fragments return null.
    if (IsRoot() && bridge && bridge->hwnd)
      return UiaHostProviderFromHwnd(bridge->hwnd, ret);
    return S_OK;
  }

  // ---- IRawElementProviderFragment -----------------------------------------
  IRawElementProviderFragment *FragForId(U64 nid)
  {
    if (!nid || !bridge) return nullptr;
    NodeProvider *p = bridge->ProviderForId(nid);
    if (!p) return nullptr;
    p->AddRef();  // caller owns the returned reference
    return static_cast<IRawElementProviderFragment *>(p);
  }

  HRESULT STDMETHODCALLTYPE Navigate(enum NavigateDirection dir,
                                     IRawElementProviderFragment **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    const AccNode *n = Node();
    if (!n || !bridge || !bridge->tree) return S_OK;
    AccTree *t = bridge->tree;

    switch (dir)
    {
      case NavigateDirection_Parent:
        if (!IsRoot()) *ret = FragForId(n->parent);  // root's parent is the host
        break;
      case NavigateDirection_FirstChild:
        if (!n->children.empty()) *ret = FragForId(n->children.front());
        break;
      case NavigateDirection_LastChild:
        if (!n->children.empty()) *ret = FragForId(n->children.back());
        break;
      case NavigateDirection_NextSibling:
      case NavigateDirection_PreviousSibling:
      {
        if (IsRoot()) break;
        const AccNode *p = t->Find(n->parent);
        if (!p) break;
        I64 idx = t->IndexInParent(id);
        if (idx < 0) break;
        I64 want = (dir == NavigateDirection_NextSibling) ? idx + 1 : idx - 1;
        if (want >= 0 && (UZ)want < p->children.size())
          *ret = FragForId(p->children[(UZ)want]);
        break;
      }
      default: break;
    }
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    // The root is hosted via the HWND; let UIA compose its runtime id from the
    // window. Inner fragments get a stable id derived from the node id.
    if (IsRoot()) return S_OK;
    SAFEARRAY *psa = SafeArrayCreateVector(VT_I4, 0, 3);
    if (!psa) return E_OUTOFMEMORY;
    int *data = nullptr;
    if (FAILED(SafeArrayAccessData(psa, (void **)&data)))
    { SafeArrayDestroy(psa); return E_FAIL; }
    data[0] = UiaAppendRuntimeId;
    data[1] = (int)(id & 0xffffffffu);
    data[2] = (int)((id >> 32) & 0xffffffffu);
    SafeArrayUnaccessData(psa);
    *ret = psa;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect *rect) override
  {
    if (!rect) return E_POINTER;
    rect->left = rect->top = rect->width = rect->height = 0;
    if (IsRoot() && bridge && bridge->hwnd)
    {
      RECT wr{};
      if (GetWindowRect(bridge->hwnd, &wr))
      {
        rect->left = wr.left; rect->top = wr.top;
        rect->width = wr.right - wr.left; rect->height = wr.bottom - wr.top;
      }
      return S_OK;
    }
    const AccNode *n = Node();
    if (!n) return S_OK;
    // Bounds are window-client, layout units. We treat layout units as client
    // pixels and convert to screen. If the app runs with layout scaling != 1,
    // the integration should pre-scale AccNode::bounds to pixels. [REVIEW]
    long ox = 0, oy = 0;
    if (bridge) bridge->ClientOrigin(&ox, &oy);
    rect->left = (double)n->bounds.x + ox;
    rect->top = (double)n->bounds.y + oy;
    rect->width = (double)n->bounds.w;
    rect->height = (double)n->bounds.h;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;  // none
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE SetFocus() override
  {
    // The editor owns keyboard focus; we cannot move it from a provider. NVDA
    // uses this rarely. Succeed as a no-op.
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    if (!bridge || !bridge->tree) return S_OK;
    NodeProvider *root = bridge->ProviderForId(bridge->tree->root);
    if (root) { root->AddRef(); *ret = static_cast<IRawElementProviderFragmentRoot *>(root); }
    return S_OK;
  }

  // ---- IRawElementProviderFragmentRoot -------------------------------------
  HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y,
                                                     IRawElementProviderFragment **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    if (!bridge || !bridge->tree) return S_OK;
    long ox = 0, oy = 0; bridge->ClientOrigin(&ox, &oy);
    double cx = x - ox, cy = y - oy;  // screen -> client
    // Deepest node whose bounds contain the point (depth-first, last match wins).
    U64 hit = bridge->tree->root;
    bridge->tree->Walk([&](const AccNode &n) {
      const AccRect &b = n.bounds;
      if (!b.Empty() && cx >= b.x && cy >= b.y && cx < b.x + b.w && cy < b.y + b.h)
        hit = n.id;
    });
    *ret = FragForId(hit);
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetFocus(IRawElementProviderFragment **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    if (!bridge || !bridge->tree) return S_OK;
    U64 f = bridge->tree->focused;
    if (f) *ret = FragForId(f);
    return S_OK;
  }

  // ---- IInvokeProvider -----------------------------------------------------
  HRESULT STDMETHODCALLTYPE Invoke() override
  {
    const AccNode *n = Node();
    if (!n || n->actions.empty() || !bridge || !bridge->do_action) return S_OK;
    // Mirror AtSpi's DoAction: invoke the first (default) action.
    bridge->do_action(n->id, n->action_cookie, 0, bridge->do_action_ud);
    return S_OK;
  }

  // ---- ITextProvider / ITextProvider2 --------------------------------------
  HRESULT STDMETHODCALLTYPE GetSelection(SAFEARRAY **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    AccTextProvider *T = Text();
    if (!T) return S_OK;
    I64 s = 0, e = 0; T->GetSelection(&s, &e);
    if (s == e) { I64 c = T->CaretOffset(); s = e = c; }  // degenerate caret range
    SAFEARRAY *psa = SafeArrayCreateVector(VT_UNKNOWN, 0, 1);
    if (!psa) return E_OUTOFMEMORY;
    LONG idx = 0;
    ITextRangeProvider *r = NewTextRange(this, s, e);
    SafeArrayPutElement(psa, &idx, r);  // AddRefs r
    if (r) r->Release();
    *ret = psa;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetVisibleRanges(SAFEARRAY **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    AccTextProvider *T = Text();
    if (!T) return S_OK;
    // Best-effort: report the whole document as visible. [REVIEW: could clip to
    // the editor's on-screen first/last line for scroll accuracy.]
    SAFEARRAY *psa = SafeArrayCreateVector(VT_UNKNOWN, 0, 1);
    if (!psa) return E_OUTOFMEMORY;
    LONG idx = 0;
    ITextRangeProvider *r = NewTextRange(this, 0, T->CharacterCount());
    SafeArrayPutElement(psa, &idx, r);
    if (r) r->Release();
    *ret = psa;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE RangeFromChild(IRawElementProviderSimple *, ITextRangeProvider **ret) override
  {
    if (!ret) return E_POINTER;
    AccTextProvider *T = Text();
    *ret = T ? NewTextRange(this, 0, 0) : nullptr;  // no child elements inside the text
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE RangeFromPoint(UiaPoint, ITextRangeProvider **ret) override
  {
    if (!ret) return E_POINTER;
    AccTextProvider *T = Text();
    // We cannot map a screen point to a character offset without per-glyph
    // metrics; return the caret range. [REVIEW]
    *ret = T ? NewTextRange(this, T->CaretOffset(), T->CaretOffset()) : nullptr;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE get_DocumentRange(ITextRangeProvider **ret) override
  {
    if (!ret) return E_POINTER;
    AccTextProvider *T = Text();
    *ret = T ? NewTextRange(this, 0, T->CharacterCount()) : nullptr;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE get_SupportedTextSelection(enum SupportedTextSelection *ret) override
  {
    if (!ret) return E_POINTER;
    *ret = SupportedTextSelection_Single;
    return S_OK;
  }

  // ITextProvider2
  HRESULT STDMETHODCALLTYPE GetCaretRange(BOOL *isActive, ITextRangeProvider **ret) override
  {
    if (!ret) return E_POINTER;
    if (isActive) *isActive = TRUE;
    AccTextProvider *T = Text();
    I64 c = T ? T->CaretOffset() : 0;
    *ret = T ? NewTextRange(this, c, c) : nullptr;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE RangeFromAnnotation(IRawElementProviderSimple *, ITextRangeProvider **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    return S_OK;
  }
};

// ===========================================================================
// TextRangeProvider : a [start,end) run over the owner node's AccTextProvider.
// ===========================================================================
struct TextRangeProvider : ITextRangeProvider
{
  NodeProvider *owner;  // AddRef'd; reaches the live AccTextProvider via the tree
  I64 start, end;
  LONG ref = 1;

  TextRangeProvider(NodeProvider *o, I64 s, I64 e) : owner(o), start(s), end(e)
  {
    if (owner) owner->AddRef();
  }
  ~TextRangeProvider() { if (owner) owner->Release(); }

  AccTextProvider *T() const { return owner ? owner->Text() : nullptr; }
  void ClampToDoc()
  {
    AccTextProvider *t = T();
    I64 cnt = t ? t->CharacterCount() : 0;
    start = Clamp64(start, 0, cnt);
    end = Clamp64(end, 0, cnt);
    if (end < start) end = start;
  }

  // ---- IUnknown ------------------------------------------------------------
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override
  {
    if (!ppv) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(ITextRangeProvider))
    { *ppv = static_cast<ITextRangeProvider *>(this); AddRef(); return S_OK; }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&ref); }
  ULONG STDMETHODCALLTYPE Release() override
  {
    LONG r = InterlockedDecrement(&ref);
    if (r == 0) delete this;
    return (ULONG)r;
  }

  // ---- ITextRangeProvider --------------------------------------------------
  HRESULT STDMETHODCALLTYPE Clone(ITextRangeProvider **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = NewTextRange(owner, start, end);
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE Compare(ITextRangeProvider *other, BOOL *ret) override
  {
    if (!ret) return E_POINTER;
    TextRangeProvider *o = static_cast<TextRangeProvider *>(other);
    *ret = (o && o->owner == owner && o->start == start && o->end == end) ? TRUE : FALSE;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE CompareEndpoints(enum TextPatternRangeEndpoint ep,
                                             ITextRangeProvider *target,
                                             enum TextPatternRangeEndpoint targetEp,
                                             int *ret) override
  {
    if (!ret) return E_POINTER;
    TextRangeProvider *o = static_cast<TextRangeProvider *>(target);
    if (!o) return E_INVALIDARG;
    I64 a = (ep == TextPatternRangeEndpoint_Start) ? start : end;
    I64 b = (targetEp == TextPatternRangeEndpoint_Start) ? o->start : o->end;
    *ret = (a < b) ? -1 : (a > b ? 1 : 0);
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE ExpandToEnclosingUnit(enum TextUnit unit) override
  {
    AccTextProvider *t = T();
    if (!t) return S_OK;
    I64 cnt = t->CharacterCount();
    if (unit == TextUnit_Document) { start = 0; end = cnt; return S_OK; }
    ClampToDoc();
    I64 s = 0, e = 0;
    t->RangeAtOffset(Clamp64(start, 0, cnt), GranForUnit(unit), &s, &e);
    start = s; end = e;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE FindAttribute(TEXTATTRIBUTEID, VARIANT, BOOL,
                                          ITextRangeProvider **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;  // attributes not modeled
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE FindText(BSTR, BOOL, BOOL, ITextRangeProvider **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;  // search not implemented [REVIEW: NVDA find uses this]
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetAttributeValue(TEXTATTRIBUTEID, VARIANT *ret) override
  {
    if (!ret) return E_POINTER;
    VariantInit(ret);
    IUnknown *notSupported = nullptr;
    HRESULT hr = UiaGetReservedNotSupportedValue(&notSupported);
    if (FAILED(hr)) return hr;
    ret->vt = VT_UNKNOWN;
    ret->punkVal = notSupported;  // ownership transfers to the VARIANT
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetBoundingRectangles(SAFEARRAY **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    AccTextProvider *t = T();
    if (!t) { *ret = SafeArrayCreateVector(VT_R8, 0, 0); return S_OK; }
    AccRect r = t->RangeExtents(start, end);
    if (r.Empty()) { *ret = SafeArrayCreateVector(VT_R8, 0, 0); return S_OK; }
    long ox = 0, oy = 0;
    if (owner && owner->bridge) owner->bridge->ClientOrigin(&ox, &oy);
    SAFEARRAY *psa = SafeArrayCreateVector(VT_R8, 0, 4);
    if (!psa) return E_OUTOFMEMORY;
    double *d = nullptr;
    if (FAILED(SafeArrayAccessData(psa, (void **)&d))) { SafeArrayDestroy(psa); return E_FAIL; }
    d[0] = (double)r.x + ox; d[1] = (double)r.y + oy; d[2] = r.w; d[3] = r.h;
    SafeArrayUnaccessData(psa);
    *ret = psa;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetEnclosingElement(IRawElementProviderSimple **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    if (owner) { owner->AddRef(); *ret = static_cast<IRawElementProviderSimple *>(owner); }
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE GetText(int maxLength, BSTR *ret) override
  {
    if (!ret) return E_POINTER;
    *ret = nullptr;
    AccTextProvider *t = T();
    if (!t) { *ret = SysAllocString(L""); return S_OK; }
    I64 s = start, e = end;
    if (maxLength >= 0 && (e - s) > maxLength) e = s + maxLength;
    std::string str = t->GetText(s, e);
    *ret = BstrFromUtf8(str);
    return S_OK;
  }

  // Move the whole range by `count` units, keeping it one unit wide.
  HRESULT STDMETHODCALLTYPE Move(enum TextUnit unit, int count, int *ret) override
  {
    if (ret) *ret = 0;
    AccTextProvider *t = T();
    if (!t || count == 0) return S_OK;
    I64 cnt = t->CharacterCount();
    AccTextProvider::Granularity g = GranForUnit(unit);
    // Normalize to a single enclosing unit first.
    ExpandToEnclosingUnit(unit);
    int moved = 0;
    if (count > 0)
    {
      for (int i = 0; i < count; i++)
      {
        if (end >= cnt) break;
        I64 s = 0, e = 0;
        t->RangeAtOffset(Clamp64(end, 0, cnt), g, &s, &e);
        if (e <= end) { if (end + 1 > cnt) break; t->RangeAtOffset(end + 1, g, &s, &e); }
        start = s; end = e; moved++;
      }
    }
    else
    {
      for (int i = 0; i < -count; i++)
      {
        if (start <= 0) break;
        I64 s = 0, e = 0;
        t->RangeAtOffset(Clamp64(start - 1, 0, cnt), g, &s, &e);
        start = s; end = e; moved--;
      }
    }
    if (ret) *ret = moved;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE MoveEndpointByUnit(enum TextPatternRangeEndpoint endpoint,
                                               enum TextUnit unit, int count, int *ret) override
  {
    if (ret) *ret = 0;
    AccTextProvider *t = T();
    if (!t || count == 0) return S_OK;
    I64 cnt = t->CharacterCount();
    AccTextProvider::Granularity g = GranForUnit(unit);
    I64 *pt = (endpoint == TextPatternRangeEndpoint_Start) ? &start : &end;
    int moved = 0;
    if (count > 0)
    {
      for (int i = 0; i < count; i++)
      {
        if (*pt >= cnt) break;
        I64 s = 0, e = 0;
        t->RangeAtOffset(Clamp64(*pt, 0, cnt), g, &s, &e);
        I64 nxt = (e > *pt) ? e : *pt + 1;
        *pt = Clamp64(nxt, 0, cnt); moved++;
      }
    }
    else
    {
      for (int i = 0; i < -count; i++)
      {
        if (*pt <= 0) break;
        I64 s = 0, e = 0;
        t->RangeAtOffset(Clamp64(*pt - 1, 0, cnt), g, &s, &e);
        I64 prv = (s < *pt) ? s : *pt - 1;
        *pt = Clamp64(prv, 0, cnt); moved--;
      }
    }
    if (start > end)  // keep ordered: collapse the other endpoint onto this one
    {
      if (endpoint == TextPatternRangeEndpoint_Start) end = start;
      else start = end;
    }
    if (ret) *ret = moved;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE MoveEndpointByRange(enum TextPatternRangeEndpoint endpoint,
                                                ITextRangeProvider *target,
                                                enum TextPatternRangeEndpoint targetEp) override
  {
    TextRangeProvider *o = static_cast<TextRangeProvider *>(target);
    if (!o) return E_INVALIDARG;
    I64 v = (targetEp == TextPatternRangeEndpoint_Start) ? o->start : o->end;
    if (endpoint == TextPatternRangeEndpoint_Start) { start = v; if (end < start) end = start; }
    else { end = v; if (start > end) start = end; }
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE Select() override
  {
    AccTextProvider *t = T();
    if (!t) return S_OK;
    if (start == end) t->SetCaretOffset(start);
    else t->SetSelection(start, end);
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE AddToSelection() override { return S_OK; }      // single-selection model
  HRESULT STDMETHODCALLTYPE RemoveFromSelection() override { return S_OK; }
  HRESULT STDMETHODCALLTYPE ScrollIntoView(BOOL) override { return S_OK; }  // [REVIEW: no scroll hook]

  HRESULT STDMETHODCALLTYPE GetChildren(SAFEARRAY **ret) override
  {
    if (!ret) return E_POINTER;
    *ret = SafeArrayCreateVector(VT_UNKNOWN, 0, 0);  // flat text, no children
    return S_OK;
  }
};

ITextRangeProvider *NewTextRange(NodeProvider *owner, I64 start, I64 end)
{
  return new TextRangeProvider(owner, start, end);
}

// ---- UiaBridge members that need NodeProvider's full definition -------------

NodeProvider *UiaBridge::ProviderForId(U64 id)
{
  if (!id) return nullptr;
  auto it = providers.find(id);
  if (it != providers.end()) return it->second;
  NodeProvider *p = new NodeProvider(this, id);  // ref == 1 held by the map
  providers.emplace(id, p);
  return p;
}

IRawElementProviderSimple *UiaBridge::RootSimple()
{
  if (!tree) return nullptr;
  NodeProvider *p = ProviderForId(tree->root);
  return p ? static_cast<IRawElementProviderSimple *>(p) : nullptr;
}

void UiaBridge::DetachAndReleaseProviders()
{
  for (auto &kv : providers)
  {
    kv.second->bridge = nullptr;  // detach: any client-held provider goes defunct
    kv.second->Release();         // drop the map's owning reference
  }
  providers.clear();
}

void UiaBridge::EmitEvent(const AccEvent &e)
{
  if (!tree) return;
  // Borrowed provider pointer (the map owns the reference). Raising an event
  // does not consume a reference.
  NodeProvider *np = ProviderForId(e.node ? e.node : tree->root);
  IRawElementProviderSimple *prov = np ? static_cast<IRawElementProviderSimple *>(np) : nullptr;
  if (!prov) return;

  switch (e.kind)
  {
    case AccEventKind::FocusChanged:
      UiaRaiseAutomationEvent(prov, UIA_AutomationFocusChangedEventId);
      break;

    case AccEventKind::CaretMoved:
    case AccEventKind::SelectionChanged:
      UiaRaiseAutomationEvent(prov, UIA_Text_TextSelectionChangedEventId);
      break;

    case AccEventKind::TextInserted:
    case AccEventKind::TextRemoved:
      UiaRaiseAutomationEvent(prov, UIA_Text_TextChangedEventId);
      break;

    case AccEventKind::NameChanged:
    {
      VARIANT oldv, newv;
      VariantInit(&oldv);
      VariantInit(&newv);
      newv.vt = VT_BSTR; newv.bstrVal = BstrFromUtf8(e.text);
      UiaRaiseAutomationPropertyChangedEvent(prov, UIA_NamePropertyId, oldv, newv);
      VariantClear(&newv);
      break;
    }

    case AccEventKind::ValueChanged:
    {
      VARIANT oldv, newv;
      VariantInit(&oldv);
      VariantInit(&newv);
      newv.vt = VT_BSTR; newv.bstrVal = BstrFromUtf8(e.text);
      UiaRaiseAutomationPropertyChangedEvent(prov, UIA_ValueValuePropertyId, oldv, newv);
      VariantClear(&newv);
      break;
    }

    case AccEventKind::StateChanged:
    {
      // i0 = AccState bit, i1 = new value (0/1). Map the few UIA cares about.
      VARIANT oldv, newv;
      VariantInit(&oldv);
      VariantInit(&newv);
      newv.vt = VT_BOOL; newv.boolVal = e.i1 ? VARIANT_TRUE : VARIANT_FALSE;
      PROPERTYID pid = 0;
      if (e.i0 == (I64)ACC_ENABLED)        pid = UIA_IsEnabledPropertyId;
      else if (e.i0 == (I64)ACC_FOCUSED)   pid = UIA_HasKeyboardFocusPropertyId;
      if (pid) UiaRaiseAutomationPropertyChangedEvent(prov, pid, oldv, newv);
      VariantClear(&newv);
      break;
    }

    case AccEventKind::NodeAdded:
    case AccEventKind::NodeRemoved:
    {
      // Notify on the parent that its children set changed (cf. AtSpi's
      // ChildrenChanged on the parent). ChildrenInvalidated avoids needing the
      // removed child's runtime id.
      const AccNode *n = tree->Find(e.node);
      U64 parent = n ? n->parent : tree->root;
      NodeProvider *pp = ProviderForId(parent ? parent : tree->root);
      if (pp)
        UiaRaiseStructureChangedEvent(static_cast<IRawElementProviderSimple *>(pp),
                                      StructureChangeType_ChildrenInvalidated, nullptr, 0);
      break;
    }

    case AccEventKind::Announcement:
    {
      // Live-region style announcement. i0: 0 polite, 1 assertive.
      // UiaRaiseNotificationEvent requires the Windows 10 (1709+) SDK. [REVIEW]
      NotificationProcessing proc =
          (e.i0 == 1) ? NotificationProcessing_ImportantAll : NotificationProcessing_All;
      BSTR msg = BstrFromUtf8(e.text);
      BSTR activity = SysAllocString(L"");
      UiaRaiseNotificationEvent(static_cast<IRawElementProviderSimple *>(
                                    ProviderForId(tree->root)),
                                NotificationKind_Other, proc, msg, activity);
      SysFreeString(msg);
      SysFreeString(activity);
      break;
    }

    case AccEventKind::TreeReset:
    case AccEventKind::DescriptionChanged:
    case AccEventKind::BoundsChanged:
    default:
      break;
  }
}

}  // namespace

// ---------------------------------------------------------------------------
// Public, externally-linked hooks for the app's WndProc / integration. These
// are intentionally NOT declared in A11y.hpp (which stays platform-neutral):
// the Windows-only integration forward-declares the one it uses. Signatures use
// width-stable scalar types so the declaration needs no Windows headers.
// ---------------------------------------------------------------------------

// Record the host HWND on a UIA bridge. Optional: A11yUiaHandleWmGetObject also
// records it on first call. `hwnd` is an HWND passed as void*.
extern "C" void A11yUiaSetHostWindow(A11yBridge *bridge, void *hwnd)
{
  UiaBridge *b = dynamic_cast<UiaBridge *>(bridge);
  if (b) b->hwnd = (HWND)hwnd;
}

// Handle a WM_GETOBJECT for UIA. Returns true (and sets *out to the LRESULT the
// WndProc should return) when the message was a UIA root request; false
// otherwise (the WndProc should fall through to DefWindowProc). `hwnd` is an
// HWND as void*; wParam/lParam/out are the raw message words.
extern "C" bool A11yUiaHandleWmGetObject(A11yBridge *bridge, void *hwnd,
                                         unsigned long long wParam,
                                         long long lParam, long long *out)
{
  UiaBridge *b = dynamic_cast<UiaBridge *>(bridge);
  if (!b) return false;
  if ((LONG)(LONG_PTR)lParam != (LONG)UiaRootObjectId) return false;  // not a UIA query
  if (!b->hwnd) b->hwnd = (HWND)hwnd;  // latch the window on first probe
  IRawElementProviderSimple *root = b->RootSimple();
  if (!root) return false;
  LRESULT res = UiaReturnRawElementProvider((HWND)hwnd, (WPARAM)wParam, (LPARAM)lParam, root);
  if (out) *out = (long long)res;
  return true;
}

Box<A11yBridge> A11yCreateUia(std::string app_name)
{
  Box<UiaBridge> b = Box<UiaBridge>::Make(std::move(app_name));
  if (!b || !b->Start()) return Box<A11yBridge>();
  return Box<A11yBridge>(static_cast<A11yBridge *>(b.Release()));
}

#else  // not Windows

Box<A11yBridge> A11yCreateUia(std::string)
{
  return Box<A11yBridge>();
}

#endif
