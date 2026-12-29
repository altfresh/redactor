// NSAccessibility (macOS) accessibility backend, over Cocoa's AppKit directly.
//
// It bridges the platform-independent AccTree to Cocoa's accessibility model by
// wrapping each AccNode in a lightweight NSObject (RedactorAXElement) that
// answers VoiceOver's attribute / parameterized-attribute / action queries by
// reading the AccTree live. A single element class routes every node; element
// identity is the (stable) AccNode id, cached in a dictionary so the same object
// is handed back across frames. Events are forwarded to VoiceOver via
// NSAccessibilityPostNotification in Update().
//
// This mirrors AtSpi.cpp one-for-one: RoleToNs <-> RoleToAtspi, the attribute
// dispatch <-> the D-Bus Properties/Accessible/Text/Action dispatch, PostForEvent
// <-> EmitEvent, and the empty-Box fallback on the wrong platform.
//
// We implement the *attribute-based* NSAccessibility protocol (the informal
// NSObject(NSAccessibility) API: accessibilityAttributeValue:, ...forParameter:,
// accessibilityPerformAction:, ...). It is still fully supported and maps 1:1 to
// every NSAccessibility*Attribute constant below; AppKit also bridges it to the
// modern formal NSAccessibility protocol (accessibilityRole, accessibilityLabel,
// accessibilityPerformPress, ...) automatically, so VoiceOver sees both.
//
// BUILD: this file is Objective-C++ and MUST be compiled as such (.mm) and
// linked with  -framework AppKit -framework Foundation . Only built on macOS
// (__APPLE__); elsewhere A11yCreateNsAccessibility returns an empty Box.

#include "A11y/A11y.hpp"

#if defined(__APPLE__)

#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

// The informal NSObject(NSAccessibility) attribute API is marked deprecated in
// recent SDKs but remains the clearest single-dispatch surface (and is bridged
// to the formal protocol by AppKit). Silence the deprecation noise here.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

#if __has_feature(objc_arc)
  #define RAX_HAS_ARC 1
#else
  #define RAX_HAS_ARC 0
#endif

// retain/release shims so the file is correct whether or not it is compiled with
// ARC. Under ARC these are no-ops and the compiler manages the strong members of
// the C++ bridge struct (Box::Make placement-news it and Box runs its dtor, so
// strong C++ members are balanced). Without ARC we manage them by hand.
static inline id RaxRetain(id obj)
{
#if RAX_HAS_ARC
  return obj;
#else
  return [obj retain];
#endif
}
static inline void RaxRelease(id obj)
{
#if !RAX_HAS_ARC
  [obj release];
#else
  (void)obj;
#endif
}

@class RedactorAXElement;
struct NsAccessibilityBridge;

namespace {

// ---- AccRole -> NSAccessibilityRole -----------------------------------------
// Mirrors RoleToAtspi. A handful of AccRoles have no dedicated Cocoa role
// (StatusBar, Separator, Document, Dialog, Heading); they fall back to the
// closest grouping/text role. See the report for the ones worth a second look.
NSString *RoleToNs(AccRole r)
{
  switch (r)
  {
    case AccRole::Application:   return NSAccessibilityApplicationRole;
    case AccRole::Window:        return NSAccessibilityWindowRole;
    case AccRole::Panel:         return NSAccessibilityGroupRole;
    case AccRole::Group:         return NSAccessibilityGroupRole;
    case AccRole::ToolBar:       return NSAccessibilityToolbarRole;
    case AccRole::StatusBar:     return NSAccessibilityGroupRole;
    case AccRole::MenuBar:       return NSAccessibilityMenuBarRole;
    case AccRole::Menu:          return NSAccessibilityMenuRole;
    case AccRole::MenuItem:      return NSAccessibilityMenuItemRole;
    case AccRole::PushButton:    return NSAccessibilityButtonRole;
    case AccRole::ToggleButton:  return NSAccessibilityButtonRole;     // + toggle subrole
    case AccRole::CheckBox:      return NSAccessibilityCheckBoxRole;
    case AccRole::RadioButton:   return NSAccessibilityRadioButtonRole;
    case AccRole::List:          return NSAccessibilityListRole;
    case AccRole::ListItem:      return NSAccessibilityRowRole;
    case AccRole::Tree:          return NSAccessibilityOutlineRole;
    case AccRole::TreeItem:      return NSAccessibilityRowRole;        // + outline row subrole
    case AccRole::TabList:       return NSAccessibilityTabGroupRole;
    case AccRole::Tab:           return NSAccessibilityRadioButtonRole; // Cocoa models tabs as radios
    case AccRole::TabPanel:      return NSAccessibilityGroupRole;
    case AccRole::Label:         return NSAccessibilityStaticTextRole;
    case AccRole::StaticText:    return NSAccessibilityStaticTextRole;
    case AccRole::Entry:         return NSAccessibilityTextFieldRole;
    case AccRole::MultilineText: return NSAccessibilityTextAreaRole;
    case AccRole::Document:      return NSAccessibilityTextAreaRole;
    case AccRole::ScrollBar:     return NSAccessibilityScrollBarRole;
    case AccRole::Separator:     return NSAccessibilitySplitterRole;
    case AccRole::Link:          return NSAccessibilityLinkRole;
    case AccRole::Image:         return NSAccessibilityImageRole;
    case AccRole::Table:         return NSAccessibilityTableRole;
    case AccRole::TableRow:      return NSAccessibilityRowRole;
    case AccRole::TableCell:     return NSAccessibilityCellRole;
    case AccRole::ComboBox:      return NSAccessibilityComboBoxRole;
    case AccRole::Dialog:        return NSAccessibilityGroupRole;      // in-window overlay, not an NSWindow
    case AccRole::Heading:       return NSAccessibilityStaticTextRole;
    default:                     return NSAccessibilityUnknownRole;
  }
}

// Subrole for the roles that need one to read correctly; nil otherwise.
NSString *SubroleToNs(AccRole r)
{
  switch (r)
  {
    case AccRole::ToggleButton: return NSAccessibilityToggleSubrole;
    case AccRole::TreeItem:     return NSAccessibilityOutlineRowSubrole;
    default:                    return nil;
  }
}

// Clamp [loc, loc+len) of an NS range against [0, count].
NSRange ClampRange(NSRange r, I64 count)
{
  long long lo = (long long)r.location;
  long long hi = lo + (long long)r.length;
  if (lo < 0) lo = 0;
  if (hi < 0) hi = 0;
  if (lo > count) lo = count;
  if (hi > count) hi = count;
  if (hi < lo) hi = lo;
  return NSMakeRange((NSUInteger)lo, (NSUInteger)(hi - lo));
}

} // namespace

// ---------------------------------------------------------------------------
// RedactorAXElement: one accessible object. Wraps an AccNode id plus non-owning
// pointers to the live tree and the bridge. Everything is read live from the
// tree so a rebuilt-each-frame AccTree needs no per-node updates here.
// ---------------------------------------------------------------------------
@interface RedactorAXElement : NSObject
{
@public
  U64 nodeId;
  AccTree *tree;                       // non-owning
  struct NsAccessibilityBridge *bridge; // non-owning
}
- (instancetype)initWithNode:(U64)nid tree:(AccTree *)t bridge:(struct NsAccessibilityBridge *)b;
@end

// The bridge struct is defined in full *before* the @implementation so element
// methods can touch its members (hostView, element cache, action callback).
struct NsAccessibilityBridge : A11yBridge
{
  std::string app_name;
  AccTree *tree = nullptr;
  NSMutableDictionary<NSNumber *, RedactorAXElement *> *elements = nil; // owns elements
  NSView *hostView = nil;              // the SDL window's contentView (see SetHostView)
  bool started = false;

  // Action callback, set by the integration so a press runs a command. Same
  // shape and name as AtSpiBridge so the integration wires it identically.
  bool (*do_action)(U64 node, U64 cookie, int action, void *ud) = nullptr;
  void *do_action_ud = nullptr;

  explicit NsAccessibilityBridge(std::string name) : app_name(std::move(name)) {}
  ~NsAccessibilityBridge() override { Stop(); }

  // ---- host NSView hook ----------------------------------------------------
  // The integration must hand us the SDL window's contentView:
  //   SDL_PropertiesID props = SDL_GetWindowProperties(win);
  //   NSWindow *w = (__bridge NSWindow *)SDL_GetPointerProperty(
  //       props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, NULL);
  //   bridge->SetHostView((__bridge void *)w.contentView);
  // and that contentView must, in turn, return our root element as its single
  // accessibility child (see RootElement below).
  void SetHostView(void *nsview)
  {
    NSView *v = (__bridge NSView *)nsview;
    if (v == hostView) return;
    id old = hostView;
    hostView = (NSView *)RaxRetain(v);
    RaxRelease(old);
  }

  // The root accessible, as an opaque pointer. The host NSView's
  // accessibilityChildren must return exactly this element, e.g. (in the view):
  //   - (NSArray *)accessibilityChildren {
  //       return @[ (__bridge id)bridge->RootElement() ];
  //   }
  // Returns nullptr before SetTree() / with no root.
  void *RootElement()
  {
    RedactorAXElement *el = ElementForId(tree ? tree->root : 0);
    return (__bridge void *)el;
  }

  // ---- element cache -------------------------------------------------------
  RedactorAXElement *ElementForId(U64 id)
  {
    if (!tree || id == 0) return nil;
    if (!tree->Find(id)) return nil;
    NSNumber *key = @(id);
    RedactorAXElement *el = [elements objectForKey:key];
    if (!el)
    {
      el = [[RedactorAXElement alloc] initWithNode:id tree:tree bridge:this];
      [elements setObject:el forKey:key];
      RaxRelease(el);  // dict owns it now (no-op under ARC)
    }
    return el;
  }
  // Like ElementForId but does not require the node to still exist (for destroy
  // notifications of nodes already gone from the tree).
  RedactorAXElement *CachedElement(U64 id)
  {
    return id ? [elements objectForKey:@(id)] : nil;
  }

  // ---- A11yBridge ----------------------------------------------------------
  bool Start() override
  {
    if (!elements) elements = [[NSMutableDictionary alloc] init];
    started = true;
    return true;  // NSAccessibility is always available in a Cocoa app.
  }

  void Stop() override
  {
    [elements removeAllObjects];
    id e = elements; elements = nil; RaxRelease(e);
    id v = hostView; hostView = nil; RaxRelease(v);
    started = false;
  }

  void SetTree(AccTree *t) override
  {
    tree = t;
    // New tree identity: drop cached elements (ids are still stable, they are
    // simply recreated lazily on demand).
    [elements removeAllObjects];
  }

  // Must be called on the main thread: Cocoa accessibility and
  // NSAccessibilityPostNotification are main-thread only.
  void Update(const std::vector<AccEvent> &events) override
  {
    if (!started || !tree) return;
    for (const AccEvent &e : events) PostForEvent(e);
  }

  // No-op on macOS: Cocoa drives accessibility from the main run loop; there is
  // no queue for us to service. (Update must still be called on the main thread.)
  void Pump() override {}

  bool Active() const override { return started; }

  void SetActionHandler(bool (*fn)(U64, U64, int, void *), void *ud) override
  {
    do_action = fn;
    do_action_ud = ud;
  }

  // ---- event -> NSAccessibility notification -------------------------------
  // Mirrors AtSpiBridge::EmitEvent, case for case.
  void PostForEvent(const AccEvent &e)
  {
    switch (e.kind)
    {
      case AccEventKind::FocusChanged:
      {
        RedactorAXElement *el = ElementForId(e.node);
        if (el) NSAccessibilityPostNotification(el, NSAccessibilityFocusedUIElementChangedNotification);
        break;
      }
      case AccEventKind::CaretMoved:
      case AccEventKind::SelectionChanged:
      {
        RedactorAXElement *el = ElementForId(e.node);
        if (el) NSAccessibilityPostNotification(el, NSAccessibilitySelectedTextChangedNotification);
        break;
      }
      case AccEventKind::ValueChanged:
      case AccEventKind::TextInserted:
      case AccEventKind::TextRemoved:
      {
        RedactorAXElement *el = ElementForId(e.node);
        if (el) NSAccessibilityPostNotification(el, NSAccessibilityValueChangedNotification);
        break;
      }
      case AccEventKind::NameChanged:
      {
        RedactorAXElement *el = ElementForId(e.node);
        if (el) NSAccessibilityPostNotification(el, NSAccessibilityTitleChangedNotification);
        break;
      }
      case AccEventKind::StateChanged:
      {
        // i0 = AccState bit, i1 = new value. Map the ones VoiceOver reacts to.
        RedactorAXElement *el = ElementForId(e.node);
        if (!el) break;
        if (e.i0 == (I64)ACC_FOCUSED)
          NSAccessibilityPostNotification(el, NSAccessibilityFocusedUIElementChangedNotification);
        else if (e.i0 == (I64)ACC_CHECKED)
          NSAccessibilityPostNotification(el, NSAccessibilityValueChangedNotification);
        else if (e.i0 == (I64)ACC_EXPANDED)
          NSAccessibilityPostNotification(el, e.i1 ? NSAccessibilityRowExpandedNotification
                                                   : NSAccessibilityRowCollapsedNotification);
        else if (e.i0 == (I64)ACC_SELECTED)
        {
          const AccNode *n = tree->Find(e.node);
          RedactorAXElement *parent = n ? ElementForId(n->parent) : nil;
          if (parent) NSAccessibilityPostNotification(parent, NSAccessibilitySelectedChildrenChangedNotification);
        }
        break;
      }
      case AccEventKind::BoundsChanged:
      {
        RedactorAXElement *el = ElementForId(e.node);
        if (el) NSAccessibilityPostNotification(el, NSAccessibilityResizedNotification);
        break;
      }
      case AccEventKind::NodeAdded:
      {
        RedactorAXElement *el = ElementForId(e.node);
        if (el) NSAccessibilityPostNotification(el, NSAccessibilityCreatedNotification);
        break;
      }
      case AccEventKind::NodeRemoved:
      {
        RedactorAXElement *el = CachedElement(e.node);
        if (el)
        {
          NSAccessibilityPostNotification(el, NSAccessibilityUIElementDestroyedNotification);
          [elements removeObjectForKey:@(e.node)];
        }
        break;
      }
      case AccEventKind::TreeReset:
      {
        [elements removeAllObjects];
        RedactorAXElement *root = ElementForId(tree->root);
        if (root) NSAccessibilityPostNotification(root, NSAccessibilityLayoutChangedNotification);
        break;
      }
      case AccEventKind::Announcement:
      {
        // Live-region style announcement, routed through the application element.
        // i0: 0 polite -> medium, 1 assertive -> high.
        NSString *msg = [NSString stringWithUTF8String:e.text.c_str()];
        if (!msg) msg = @"";
        NSNumber *prio = @(e.i0 ? NSAccessibilityPriorityHigh : NSAccessibilityPriorityMedium);
        NSDictionary *info = @{ NSAccessibilityAnnouncementKey : msg,
                                NSAccessibilityPriorityKey     : prio };
        NSAccessibilityPostNotificationWithUserInfo(
            NSApp, NSAccessibilityAnnouncementRequestedNotification, info);
        break;
      }
      default:
        break;
    }
  }
};

@implementation RedactorAXElement

- (instancetype)initWithNode:(U64)nid tree:(AccTree *)t bridge:(struct NsAccessibilityBridge *)b
{
  self = [super init];
  if (self) { nodeId = nid; tree = t; bridge = b; }
  return self;
}

- (const AccNode *)node { return tree ? tree->Find(nodeId) : nullptr; }

- (BOOL)isRoot
{
  const AccNode *n = [self node];
  return n && tree && n->id == tree->root;
}

// ---- window-relative AccRect -> screen NSRect (bottom-left origin) ----------
// AccRect is window-relative in layout units with a top-left origin. Cocoa
// accessibility wants screen coordinates with a bottom-left origin. We route
// through the host view/window. Returns NSZeroRect if we cannot place it.
// NOTE: verify the flip and unit scale (HiDPI/backing) on a real build; this is
// best-effort without the live view geometry.
- (NSRect)screenRectFromAcc:(AccRect)r
{
  NSView *v = bridge ? bridge->hostView : nil;
  if (!v || !v.window) return NSZeroRect;
  NSRect local = NSMakeRect(r.x, r.y, r.w, r.h);
  if (![v isFlipped])
    local.origin.y = v.bounds.size.height - r.y - r.h;  // top-left -> bottom-left
  NSRect inWindow = [v convertRect:local toView:nil];
  return [v.window convertRectToScreen:inWindow];
}

- (BOOL)isAccessibilityElement { return YES; }
- (BOOL)accessibilityIsIgnored { return NO; }
- (BOOL)accessibilityNotifiesWhenDestroyed { return YES; }

// Convenience classifiers mirroring the value/title logic.
- (BOOL)isTextNode { const AccNode *n=[self node]; return n && n->text; }
- (BOOL)isStaticNode
{
  const AccNode *n=[self node];
  return n && (n->role==AccRole::StaticText || n->role==AccRole::Label || n->role==AccRole::Heading);
}
- (BOOL)isCheckNode
{
  const AccNode *n=[self node];
  return n && (n->role==AccRole::CheckBox || n->role==AccRole::RadioButton ||
               n->role==AccRole::ToggleButton);
}

// ---- attribute names -------------------------------------------------------
- (NSArray *)accessibilityAttributeNames
{
  const AccNode *n = [self node];
  NSMutableArray *a = [NSMutableArray arrayWithObjects:
      NSAccessibilityRoleAttribute,
      NSAccessibilityRoleDescriptionAttribute,
      NSAccessibilityParentAttribute,
      NSAccessibilityWindowAttribute,
      NSAccessibilityTopLevelUIElementAttribute,
      NSAccessibilityPositionAttribute,
      NSAccessibilitySizeAttribute,
      NSAccessibilityEnabledAttribute,
      NSAccessibilityFocusedAttribute,
      nil];
  if (!n) return a;

  if (SubroleToNs(n->role)) [a addObject:NSAccessibilitySubroleAttribute];
  if (!n->children.empty()) [a addObject:NSAccessibilityChildrenAttribute];
  if (!n->description.empty()) [a addObject:NSAccessibilityHelpAttribute];

  BOOL hasTitle = (![self isStaticNode]) && !n->name.empty();
  if (hasTitle) [a addObject:NSAccessibilityTitleAttribute];

  BOOL hasValue = [self isTextNode] || [self isCheckNode] || [self isStaticNode] || !n->value.empty();
  if (hasValue) [a addObject:NSAccessibilityValueAttribute];

  if ([self isTextNode])
  {
    [a addObjectsFromArray:@[
        NSAccessibilityNumberOfCharactersAttribute,
        NSAccessibilitySelectedTextAttribute,
        NSAccessibilitySelectedTextRangeAttribute,
        NSAccessibilitySelectedTextRangesAttribute,
        NSAccessibilityInsertionPointLineNumberAttribute,
        NSAccessibilityVisibleCharacterRangeAttribute ]];
  }
  return a;
}

// ---- attribute values ------------------------------------------------------
- (id)accessibilityAttributeValue:(NSString *)attribute
{
  const AccNode *n = [self node];

  if ([attribute isEqualToString:NSAccessibilityRoleAttribute])
    return RoleToNs(n ? n->role : AccRole::Unknown);
  if ([attribute isEqualToString:NSAccessibilitySubroleAttribute])
    return n ? SubroleToNs(n->role) : nil;
  if ([attribute isEqualToString:NSAccessibilityRoleDescriptionAttribute])
    return NSAccessibilityRoleDescription(RoleToNs(n ? n->role : AccRole::Unknown),
                                          n ? SubroleToNs(n->role) : nil);

  if ([attribute isEqualToString:NSAccessibilityParentAttribute])
  {
    if (!n) return nil;
    if ([self isRoot]) return bridge ? bridge->hostView : nil;  // connect to the real view chain
    return bridge ? bridge->ElementForId(n->parent) : nil;
  }
  if ([attribute isEqualToString:NSAccessibilityWindowAttribute] ||
      [attribute isEqualToString:NSAccessibilityTopLevelUIElementAttribute])
  {
    NSView *v = bridge ? bridge->hostView : nil;
    return v ? [v accessibilityAttributeValue:attribute] : nil;
  }
  if ([attribute isEqualToString:NSAccessibilityChildrenAttribute])
  {
    NSMutableArray *kids = [NSMutableArray array];
    if (n && bridge)
      for (U64 c : n->children)
      {
        RedactorAXElement *ce = bridge->ElementForId(c);
        if (ce) [kids addObject:ce];
      }
    return kids;
  }

  if ([attribute isEqualToString:NSAccessibilityPositionAttribute])
  {
    NSRect r = [self screenRectFromAcc:(n ? n->bounds : AccRect{})];
    return [NSValue valueWithPoint:r.origin];  // bottom-left, screen
  }
  if ([attribute isEqualToString:NSAccessibilitySizeAttribute])
  {
    NSRect r = [self screenRectFromAcc:(n ? n->bounds : AccRect{})];
    return [NSValue valueWithSize:r.size];
  }
  if ([attribute isEqualToString:NSAccessibilityEnabledAttribute])
    return @((n && (n->states & ACC_ENABLED)) ? YES : NO);
  if ([attribute isEqualToString:NSAccessibilityFocusedAttribute])
    return @((n && (n->states & ACC_FOCUSED)) ? YES : NO);

  if ([attribute isEqualToString:NSAccessibilityTitleAttribute])
    return (n && ![self isStaticNode]) ? [NSString stringWithUTF8String:n->name.c_str()] : @"";
  if ([attribute isEqualToString:NSAccessibilityHelpAttribute])
    return n ? [NSString stringWithUTF8String:n->description.c_str()] : @"";

  if ([attribute isEqualToString:NSAccessibilityValueAttribute])
  {
    if (!n) return nil;
    if ([self isTextNode])
    {
      I64 cnt = n->text->CharacterCount();
      return [NSString stringWithUTF8String:n->text->GetText(0, cnt).c_str()];
    }
    if ([self isCheckNode]) return @((n->states & ACC_CHECKED) ? 1 : 0);
    if ([self isStaticNode]) return [NSString stringWithUTF8String:n->name.c_str()];
    return [NSString stringWithUTF8String:n->value.c_str()];
  }

  // ---- text node attributes ----
  if (n && n->text)
  {
    AccTextProvider *T = n->text;
    if ([attribute isEqualToString:NSAccessibilityNumberOfCharactersAttribute])
      return @((long long)T->CharacterCount());
    if ([attribute isEqualToString:NSAccessibilitySelectedTextAttribute])
    {
      I64 s=0,e=0; T->GetSelection(&s,&e);
      return [NSString stringWithUTF8String:T->GetText(s,e).c_str()];
    }
    if ([attribute isEqualToString:NSAccessibilitySelectedTextRangeAttribute])
    {
      I64 s=0,e=0; T->GetSelection(&s,&e);
      return [NSValue valueWithRange:NSMakeRange((NSUInteger)s, (NSUInteger)(e-s))];
    }
    if ([attribute isEqualToString:NSAccessibilitySelectedTextRangesAttribute])
    {
      I64 s=0,e=0; T->GetSelection(&s,&e);
      return @[ [NSValue valueWithRange:NSMakeRange((NSUInteger)s, (NSUInteger)(e-s))] ];
    }
    if ([attribute isEqualToString:NSAccessibilityInsertionPointLineNumberAttribute])
      return @((long long)T->LineAtOffset(T->CaretOffset()));
    if ([attribute isEqualToString:NSAccessibilityVisibleCharacterRangeAttribute])
      return [NSValue valueWithRange:NSMakeRange(0, (NSUInteger)T->CharacterCount())];
  }

  return nil;
}

// ---- settable attributes ---------------------------------------------------
- (BOOL)accessibilityIsAttributeSettable:(NSString *)attribute
{
  const AccNode *n = [self node];
  if ([attribute isEqualToString:NSAccessibilitySelectedTextRangeAttribute])
    return (n && n->text && (n->states & ACC_EDITABLE)) ? YES : NO;
  if ([attribute isEqualToString:NSAccessibilityFocusedAttribute])
    return (n && (n->states & ACC_FOCUSABLE)) ? YES : NO;
  return NO;
}

- (void)accessibilitySetValue:(id)value forAttribute:(NSString *)attribute
{
  const AccNode *n = [self node];
  if (!n || !n->text) return;
  if ([attribute isEqualToString:NSAccessibilitySelectedTextRangeAttribute] &&
      [value isKindOfClass:[NSValue class]])
  {
    NSRange r = ClampRange([value rangeValue], n->text->CharacterCount());
    if (r.length == 0) n->text->SetCaretOffset((I64)r.location);
    else               n->text->SetSelection((I64)r.location, (I64)(r.location + r.length));
  }
  // NSAccessibilityFocusedAttribute set: our model has no programmatic focus
  // grab; left as a no-op (the app owns focus).
}

// ---- parameterized attributes (text) ---------------------------------------
- (NSArray *)accessibilityParameterizedAttributeNames
{
  const AccNode *n = [self node];
  if (!n || !n->text) return @[];
  return @[
      NSAccessibilityStringForRangeParameterizedAttribute,
      NSAccessibilityAttributedStringForRangeParameterizedAttribute,
      NSAccessibilityLineForIndexParameterizedAttribute,
      NSAccessibilityRangeForLineParameterizedAttribute,
      NSAccessibilityRangeForIndexParameterizedAttribute,
      NSAccessibilityBoundsForRangeParameterizedAttribute ];
}

- (id)accessibilityAttributeValue:(NSString *)attribute forParameter:(id)parameter
{
  const AccNode *n = [self node];
  if (!n || !n->text) return nil;
  AccTextProvider *T = n->text;
  I64 count = T->CharacterCount();

  if ([attribute isEqualToString:NSAccessibilityStringForRangeParameterizedAttribute])
  {
    NSRange r = ClampRange([parameter rangeValue], count);
    return [NSString stringWithUTF8String:T->GetText((I64)r.location,
                                                      (I64)(r.location + r.length)).c_str()];
  }
  if ([attribute isEqualToString:NSAccessibilityAttributedStringForRangeParameterizedAttribute])
  {
    NSRange r = ClampRange([parameter rangeValue], count);
    NSString *s = [NSString stringWithUTF8String:T->GetText((I64)r.location,
                                                            (I64)(r.location + r.length)).c_str()];
    return [[NSAttributedString alloc] initWithString:(s ? s : @"")];
  }
  if ([attribute isEqualToString:NSAccessibilityLineForIndexParameterizedAttribute])
  {
    long long idx = [parameter longLongValue];
    return @((long long)T->LineAtOffset((I64)idx));
  }
  if ([attribute isEqualToString:NSAccessibilityRangeForLineParameterizedAttribute])
  {
    long long line = [parameter longLongValue];
    I64 s=0,e=0; T->LineRange((I64)line, &s, &e);
    return [NSValue valueWithRange:NSMakeRange((NSUInteger)s, (NSUInteger)(e-s))];
  }
  if ([attribute isEqualToString:NSAccessibilityRangeForIndexParameterizedAttribute])
  {
    // Backed by word granularity per the integration spec (the word run that
    // contains the index). VoiceOver uses this to step by word.
    long long idx = [parameter longLongValue];
    I64 s=0,e=0; T->RangeAtOffset((I64)idx, AccTextProvider::GRAN_WORD, &s, &e);
    return [NSValue valueWithRange:NSMakeRange((NSUInteger)s, (NSUInteger)(e-s))];
  }
  if ([attribute isEqualToString:NSAccessibilityBoundsForRangeParameterizedAttribute])
  {
    NSRange r = ClampRange([parameter rangeValue], count);
    AccRect ext = T->RangeExtents((I64)r.location, (I64)(r.location + r.length));
    NSRect scr = ext.Empty() ? NSZeroRect : [self screenRectFromAcc:ext];
    return [NSValue valueWithRect:scr];
  }
  return nil;
}

// ---- actions ---------------------------------------------------------------
// Our AccNode exposes an ordered action list; on macOS the standard primary
// action is "press". We expose NSAccessibilityPressAction when the node has any
// action, and route it to action index 0 (the activate action), mirroring how
// AtSpi's DoAction(0) runs the primary action. AppKit also bridges this to the
// modern -accessibilityPerformPress.
- (NSArray *)accessibilityActionNames
{
  const AccNode *n = [self node];
  if (n && !n->actions.empty()) return @[ NSAccessibilityPressAction ];
  return @[];
}

- (NSString *)accessibilityActionDescription:(NSString *)action
{
  const AccNode *n = [self node];
  if ([action isEqualToString:NSAccessibilityPressAction] && n && !n->actions.empty())
    return [NSString stringWithUTF8String:n->actions[0].c_str()];
  return NSAccessibilityActionDescription(action);
}

- (void)accessibilityPerformAction:(NSString *)action
{
  const AccNode *n = [self node];
  if (!n || !bridge || !bridge->do_action) return;
  if ([action isEqualToString:NSAccessibilityPressAction] && !n->actions.empty())
    bridge->do_action(n->id, n->action_cookie, 0, bridge->do_action_ud);
}

// ---- focus / hit testing ---------------------------------------------------
- (id)accessibilityFocusedUIElement
{
  return bridge ? bridge->ElementForId(tree ? tree->focused : 0) : nil;
}

// Point is in screen coordinates (bottom-left origin). Recurse to the deepest
// child whose screen rect contains it. Best-effort; depends on screenRectFromAcc
// being correct (see its note).
- (id)accessibilityHitTest:(NSPoint)point
{
  const AccNode *n = [self node];
  if (!n || !bridge) return self;
  for (U64 c : n->children)
  {
    RedactorAXElement *ce = bridge->ElementForId(c);
    if (!ce) continue;
    NSRect r = [ce screenRectFromAcc:[ce node] ? [ce node]->bounds : AccRect{}];
    if (NSPointInRect(point, r)) return [ce accessibilityHitTest:point];
  }
  return self;
}

@end

#pragma clang diagnostic pop

// ---------------------------------------------------------------------------
Box<A11yBridge> A11yCreateNsAccessibility(std::string app_name)
{
  Box<NsAccessibilityBridge> b = Box<NsAccessibilityBridge>::Make(std::move(app_name));
  if (!b->Start()) return Box<A11yBridge>();
  return Box<A11yBridge>(static_cast<A11yBridge *>(b.Release()));
}

#else  // not macOS

Box<A11yBridge> A11yCreateNsAccessibility(std::string)
{
  return Box<A11yBridge>();
}

#endif
