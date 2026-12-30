// AT-SPI (Linux) accessibility backend, over libdbus directly (no GLib/ATK).
//
// It connects to the a11y bus, registers the application with the AT-SPI
// registry (Socket.Embed), and answers the registry/screen-reader's D-Bus
// queries by reading the AccTree. Object paths encode node ids so any node can
// be addressed; a single fallback handler routes every accessible path.
//
// Implemented interfaces: Accessible, Application, Component, Text, Action,
// plus org.freedesktop.DBus.Properties and Introspectable. Events (caret moved,
// focus, state/text changes, children changed) are emitted as AT-SPI signals.
//
// Only built on Linux (REDACTOR_A11Y_ATSPI); elsewhere A11yCreateAtSpi returns
// an empty Box.

#include "A11y/A11y.hpp"

#if defined(REDACTOR_A11Y_ATSPI)

#include <dbus/dbus.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

// ---- ATSPI numeric constants (atspi-constants.h) ----------------------------
enum {
  ATSPI_COORD_TYPE_SCREEN = 0,
  ATSPI_COORD_TYPE_WINDOW = 1,
};

// AtspiRole values we use.
enum {
  ROLE_INVALID = 0, ROLE_CHECK_BOX = 7, ROLE_COMBO_BOX = 11, ROLE_DIALOG = 16,
  ROLE_FRAME = 23, ROLE_IMAGE = 27, ROLE_LABEL = 29, ROLE_LIST = 31,
  ROLE_LIST_ITEM = 32, ROLE_MENU = 33, ROLE_MENU_BAR = 34, ROLE_MENU_ITEM = 35,
  ROLE_PAGE_TAB = 37, ROLE_PAGE_TAB_LIST = 38, ROLE_PANEL = 39,
  ROLE_PROGRESS_BAR = 42, ROLE_PUSH_BUTTON = 43, ROLE_RADIO_BUTTON = 44,
  ROLE_SCROLL_BAR = 48, ROLE_SEPARATOR = 50, ROLE_STATUS_BAR = 54,
  ROLE_TABLE = 55, ROLE_TABLE_CELL = 56, ROLE_TEXT = 61, ROLE_TOGGLE_BUTTON = 62,
  ROLE_TOOL_BAR = 63, ROLE_TREE = 65, ROLE_UNKNOWN = 67, ROLE_WINDOW = 69,
  ROLE_APPLICATION = 75, ROLE_ENTRY = 79, ROLE_DOCUMENT_FRAME = 82,
  ROLE_HEADING = 83, ROLE_LINK = 88,
};

// AtspiStateType bit indices.
enum {
  ST_ACTIVE = 1, ST_CHECKED = 4, ST_EDITABLE = 7, ST_ENABLED = 8,
  ST_EXPANDABLE = 9, ST_EXPANDED = 10, ST_FOCUSABLE = 11, ST_FOCUSED = 12,
  ST_MODAL = 16, ST_MULTI_LINE = 17, ST_SELECTABLE = 22, ST_SELECTED = 23,
  ST_SENSITIVE = 24, ST_SHOWING = 25, ST_VISIBLE = 30, ST_HAS_POPUP = 42,
  ST_READ_ONLY = 43,
};

// AtspiTextGranularity.
enum {
  GRAN_ATSPI_CHAR = 0, GRAN_ATSPI_WORD = 1, GRAN_ATSPI_SENTENCE = 2,
  GRAN_ATSPI_LINE = 3, GRAN_ATSPI_PARAGRAPH = 4,
};

const char *IFACE_ACCESSIBLE   = "org.a11y.atspi.Accessible";
const char *IFACE_APPLICATION  = "org.a11y.atspi.Application";
const char *IFACE_COMPONENT    = "org.a11y.atspi.Component";
const char *IFACE_TEXT         = "org.a11y.atspi.Text";
const char *IFACE_ACTION       = "org.a11y.atspi.Action";
const char *IFACE_PROPERTIES   = "org.freedesktop.DBus.Properties";
const char *IFACE_INTROSPECT   = "org.freedesktop.DBus.Introspectable";

const char *ACC_ROOT_PATH      = "/org/a11y/atspi/accessible/root";
const char *ACC_NULL_PATH      = "/org/a11y/atspi/accessible/null";
const char *ACC_PATH_PREFIX    = "/org/a11y/atspi/accessible/";

int RoleToAtspi(AccRole r)
{
  switch (r)
  {
    case AccRole::Application:   return ROLE_APPLICATION;
    case AccRole::Window:        return ROLE_FRAME;
    case AccRole::Panel:         return ROLE_PANEL;
    case AccRole::Group:         return ROLE_PANEL;
    case AccRole::ToolBar:       return ROLE_TOOL_BAR;
    case AccRole::StatusBar:     return ROLE_STATUS_BAR;
    case AccRole::MenuBar:       return ROLE_MENU_BAR;
    case AccRole::Menu:          return ROLE_MENU;
    case AccRole::MenuItem:      return ROLE_MENU_ITEM;
    case AccRole::PushButton:    return ROLE_PUSH_BUTTON;
    case AccRole::ToggleButton:  return ROLE_TOGGLE_BUTTON;
    case AccRole::CheckBox:      return ROLE_CHECK_BOX;
    case AccRole::RadioButton:   return ROLE_RADIO_BUTTON;
    case AccRole::List:          return ROLE_LIST;
    case AccRole::ListItem:      return ROLE_LIST_ITEM;
    case AccRole::Tree:          return ROLE_TREE;
    case AccRole::TreeItem:      return ROLE_LIST_ITEM;
    case AccRole::TabList:       return ROLE_PAGE_TAB_LIST;
    case AccRole::Tab:           return ROLE_PAGE_TAB;
    case AccRole::TabPanel:      return ROLE_PANEL;
    case AccRole::Label:         return ROLE_LABEL;
    case AccRole::StaticText:    return ROLE_TEXT;
    case AccRole::Entry:         return ROLE_ENTRY;
    case AccRole::MultilineText: return ROLE_TEXT;
    case AccRole::Document:      return ROLE_DOCUMENT_FRAME;
    case AccRole::ScrollBar:     return ROLE_SCROLL_BAR;
    case AccRole::Separator:     return ROLE_SEPARATOR;
    case AccRole::Link:          return ROLE_LINK;
    case AccRole::Image:         return ROLE_IMAGE;
    case AccRole::Table:         return ROLE_TABLE;
    case AccRole::TableRow:      return ROLE_PANEL;
    case AccRole::TableCell:     return ROLE_TABLE_CELL;
    case AccRole::ComboBox:      return ROLE_COMBO_BOX;
    case AccRole::Dialog:        return ROLE_DIALOG;
    case AccRole::Heading:       return ROLE_HEADING;
    default:                     return ROLE_UNKNOWN;
  }
}

const char *RoleName(AccRole r)
{
  switch (r)
  {
    case AccRole::Application:   return "application";
    case AccRole::Window:        return "frame";
    case AccRole::Panel:         return "panel";
    case AccRole::Group:         return "panel";
    case AccRole::ToolBar:       return "tool bar";
    case AccRole::StatusBar:     return "statusbar";
    case AccRole::MenuBar:       return "menu bar";
    case AccRole::Menu:          return "menu";
    case AccRole::MenuItem:      return "menu item";
    case AccRole::PushButton:    return "push button";
    case AccRole::ToggleButton:  return "toggle button";
    case AccRole::CheckBox:      return "check box";
    case AccRole::RadioButton:   return "radio button";
    case AccRole::List:          return "list";
    case AccRole::ListItem:      return "list item";
    case AccRole::Tree:          return "tree";
    case AccRole::TreeItem:      return "list item";
    case AccRole::TabList:       return "page tab list";
    case AccRole::Tab:           return "page tab";
    case AccRole::TabPanel:      return "panel";
    case AccRole::Label:         return "label";
    case AccRole::StaticText:    return "text";
    case AccRole::Entry:         return "entry";
    case AccRole::MultilineText: return "text";
    case AccRole::Document:      return "document frame";
    case AccRole::ScrollBar:     return "scroll bar";
    case AccRole::Separator:     return "separator";
    case AccRole::Link:          return "link";
    case AccRole::Image:         return "image";
    case AccRole::Table:         return "table";
    case AccRole::TableRow:      return "panel";
    case AccRole::TableCell:     return "table cell";
    case AccRole::ComboBox:      return "combo box";
    case AccRole::Dialog:        return "dialog";
    case AccRole::Heading:       return "heading";
    default:                     return "unknown";
  }
}

// Map an AccNode's state bits to the 64-bit AT-SPI state set.
void StateSet(const AccNode &n, dbus_uint32_t out[2])
{
  U64 s = 0;
  auto set = [&](int bit) { s |= (1ull << bit); };
  U32 st = n.states;
  if (st & ACC_FOCUSABLE)  set(ST_FOCUSABLE);
  if (st & ACC_FOCUSED)    set(ST_FOCUSED);
  if (st & ACC_SELECTABLE) set(ST_SELECTABLE);
  if (st & ACC_SELECTED)   set(ST_SELECTED);
  if (st & ACC_EDITABLE)   set(ST_EDITABLE);
  if (st & ACC_MULTILINE)  set(ST_MULTI_LINE);
  if (st & ACC_READONLY)   set(ST_READ_ONLY);
  if (st & ACC_EXPANDABLE) set(ST_EXPANDABLE);
  if (st & ACC_EXPANDED)   set(ST_EXPANDED);
  if (st & ACC_CHECKED)    set(ST_CHECKED);
  if (st & ACC_HASPOPUP)   set(ST_HAS_POPUP);
  if (st & ACC_ACTIVE)     set(ST_ACTIVE);
  if (st & ACC_MODAL)      set(ST_MODAL);
  if (st & ACC_ENABLED)  { set(ST_ENABLED); set(ST_SENSITIVE); }
  if (st & ACC_VISIBLE)    set(ST_VISIBLE);
  if (st & ACC_SHOWING)    set(ST_SHOWING);
  out[0] = (dbus_uint32_t)(s & 0xffffffffu);
  out[1] = (dbus_uint32_t)(s >> 32);
}

// ---- D-Bus append helpers ---------------------------------------------------
void AppendStr(DBusMessageIter *it, const char *s)
{
  if (!s) s = "";
  dbus_message_iter_append_basic(it, DBUS_TYPE_STRING, &s);
}

struct AtSpiBridge : A11yBridge
{
  std::string app_name;
  DBusConnection *bus = nullptr;   // the a11y bus (private connection)
  AccTree *tree = nullptr;
  std::string unique;              // our unique name on the a11y bus
  std::string parent_name;         // the socket (desktop) returned by Embed
  std::string parent_path;
  bool registered = false;

  explicit AtSpiBridge(std::string name) : app_name(std::move(name)) {}
  ~AtSpiBridge() override { Stop(); }

  // ---- object path <-> node id ---------------------------------------------
  std::string PathForId(U64 id) const
  {
    if (tree && id == tree->root) return ACC_ROOT_PATH;
    if (id == 0) return ACC_NULL_PATH;
    return std::string(ACC_PATH_PREFIX) + std::to_string(id);
  }
  U64 IdForPath(const char *path) const
  {
    if (!path) return 0;
    if (std::strcmp(path, ACC_ROOT_PATH) == 0) return tree ? tree->root : 0;
    const char *tail = std::strrchr(path, '/');
    if (!tail) return 0;
    tail++;
    if (std::strcmp(tail, "root") == 0) return tree ? tree->root : 0;
    if (std::strcmp(tail, "null") == 0) return 0;
    return (U64)strtoull(tail, nullptr, 10);
  }

  // Append a (so) accessible reference for a node id (our bus name + path).
  void AppendRef(DBusMessageIter *it, U64 id)
  {
    DBusMessageIter sub;
    dbus_message_iter_open_container(it, DBUS_TYPE_STRUCT, nullptr, &sub);
    const char *name = unique.c_str();
    std::string path = PathForId(id);
    const char *p = path.c_str();
    dbus_message_iter_append_basic(&sub, DBUS_TYPE_STRING, &name);
    dbus_message_iter_append_basic(&sub, DBUS_TYPE_OBJECT_PATH, &p);
    dbus_message_iter_close_container(it, &sub);
  }
  void AppendRefExplicit(DBusMessageIter *it, const char *name, const char *path)
  {
    DBusMessageIter sub;
    dbus_message_iter_open_container(it, DBUS_TYPE_STRUCT, nullptr, &sub);
    dbus_message_iter_append_basic(&sub, DBUS_TYPE_STRING, &name);
    dbus_message_iter_append_basic(&sub, DBUS_TYPE_OBJECT_PATH, &path);
    dbus_message_iter_close_container(it, &sub);
  }

  // ---- A11yBridge ----------------------------------------------------------
  bool Start() override
  {
    DBusError err;
    dbus_error_init(&err);

    // Find the a11y bus address via the session bus.
    DBusConnection *session = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (!session || dbus_error_is_set(&err)) { dbus_error_free(&err); return false; }
    dbus_connection_set_exit_on_disconnect(session, FALSE);

    std::string a11y_addr;
    {
      DBusMessage *m = dbus_message_new_method_call(
          "org.a11y.Bus", "/org/a11y/bus", "org.a11y.Bus", "GetAddress");
      if (m)
      {
        DBusMessage *r = dbus_connection_send_with_reply_and_block(session, m, 2000, &err);
        dbus_message_unref(m);
        if (r)
        {
          const char *addr = nullptr;
          if (dbus_message_get_args(r, &err, DBUS_TYPE_STRING, &addr, DBUS_TYPE_INVALID) && addr)
            a11y_addr = addr;
          dbus_message_unref(r);
        }
      }
    }
    dbus_error_free(&err);
    if (a11y_addr.empty()) return false;  // no a11y bus: accessibility is off

    dbus_error_init(&err);
    bus = dbus_connection_open_private(a11y_addr.c_str(), &err);
    if (!bus || dbus_error_is_set(&err)) { dbus_error_free(&err); bus = nullptr; return false; }
    dbus_connection_set_exit_on_disconnect(bus, FALSE);
    if (!dbus_bus_register(bus, &err)) { dbus_error_free(&err); return false; }
    unique = dbus_bus_get_unique_name(bus);

    // Route every accessible object path through one handler.
    DBusObjectPathVTable vt;
    std::memset(&vt, 0, sizeof(vt));
    vt.message_function = &AtSpiBridge::DispatchThunk;
    dbus_connection_register_fallback(bus, "/org/a11y/atspi", &vt, this);
    // Also the application root (same handler).
    dbus_error_free(&err);
    return true;
  }

  void RegisterWithRegistry()
  {
    if (registered || !bus || !tree) return;
    DBusError err; dbus_error_init(&err);
    DBusMessage *m = dbus_message_new_method_call(
        "org.a11y.atspi.Registry", ACC_ROOT_PATH,
        "org.a11y.atspi.Socket", "Embed");
    if (!m) { dbus_error_free(&err); return; }
    DBusMessageIter it;
    dbus_message_iter_init_append(m, &it);
    AppendRef(&it, tree->root);  // our plug: (unique, root path)
    DBusMessage *r = dbus_connection_send_with_reply_and_block(bus, m, 2000, &err);
    dbus_message_unref(m);
    if (r)
    {
      DBusMessageIter rit, sub;
      if (dbus_message_iter_init(r, &rit) &&
          dbus_message_iter_get_arg_type(&rit) == DBUS_TYPE_STRUCT)
      {
        dbus_message_iter_recurse(&rit, &sub);
        const char *nm = nullptr, *pp = nullptr;
        if (dbus_message_iter_get_arg_type(&sub) == DBUS_TYPE_STRING)
          dbus_message_iter_get_basic(&sub, &nm);
        dbus_message_iter_next(&sub);
        if (dbus_message_iter_get_arg_type(&sub) == DBUS_TYPE_OBJECT_PATH)
          dbus_message_iter_get_basic(&sub, &pp);
        if (nm) parent_name = nm;
        if (pp) parent_path = pp;
      }
      dbus_message_unref(r);
      registered = true;
    }
    dbus_error_free(&err);
  }

  void Stop() override
  {
    if (bus)
    {
      dbus_connection_flush(bus);
      dbus_connection_close(bus);
      dbus_connection_unref(bus);
      bus = nullptr;
    }
    registered = false;
  }

  void SetTree(AccTree *t) override
  {
    tree = t;
    RegisterWithRegistry();
  }

  void Update(const std::vector<AccEvent> &events) override
  {
    if (!bus || !tree) return;
    for (const AccEvent &e : events) EmitEvent(e);
  }

  void Pump() override
  {
    if (!bus) return;
    if (!registered) RegisterWithRegistry();
    // Dispatch all pending messages without blocking.
    while (dbus_connection_read_write_dispatch(bus, 0))
    {
      if (dbus_connection_get_dispatch_status(bus) == DBUS_DISPATCH_DATA_REMAINS)
        continue;
      break;
    }
  }

  bool Active() const override { return registered; }

  void SetActionHandler(bool (*fn)(U64, U64, int, void *), void *ud) override
  {
    do_action = fn;
    do_action_ud = ud;
  }

  // ---- event emission ------------------------------------------------------
  // AT-SPI object events: signal org.a11y.atspi.Event.Object, member = the
  // event type, body = (siiv(so)) : detail string, detail1, detail2, any_data,
  // source reference.
  void EmitObject(U64 node, const char *member, const char *detail,
                  dbus_int32_t d1, dbus_int32_t d2,
                  int variant_type = 0, const void *variant_val = nullptr)
  {
    if (!bus) return;
    std::string path = PathForId(node);
    DBusMessage *sig = dbus_message_new_signal(
        path.c_str(), "org.a11y.atspi.Event.Object", member);
    if (!sig) return;
    DBusMessageIter it;
    dbus_message_iter_init_append(sig, &it);
    AppendStr(&it, detail ? detail : "");
    dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &d1);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &d2);
    // any_data variant
    DBusMessageIter v;
    if (variant_type == DBUS_TYPE_STRING)
    {
      dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &v);
      const char *s = variant_val ? (const char *)variant_val : "";
      dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &s);
      dbus_message_iter_close_container(&it, &v);
    }
    else if (variant_type == DBUS_TYPE_INT32)
    {
      dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "i", &v);
      dbus_int32_t iv = variant_val ? *(const dbus_int32_t *)variant_val : 0;
      dbus_message_iter_append_basic(&v, DBUS_TYPE_INT32, &iv);
      dbus_message_iter_close_container(&it, &v);
    }
    else
    {
      // empty variant: an int32 0
      dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "i", &v);
      dbus_int32_t z = 0;
      dbus_message_iter_append_basic(&v, DBUS_TYPE_INT32, &z);
      dbus_message_iter_close_container(&it, &v);
    }
    // source reference (so)
    AppendRef(&it, node);
    dbus_connection_send(bus, sig, nullptr);
    dbus_message_unref(sig);
  }

  void EmitEvent(const AccEvent &e)
  {
    switch (e.kind)
    {
      case AccEventKind::FocusChanged:
        EmitObject(e.node, "StateChanged", "focused", 1, 0);
        EmitObject(e.node, "StateChanged", "selected", 1, 0);
        break;
      case AccEventKind::CaretMoved:
        EmitObject(e.node, "TextCaretMoved", "", (dbus_int32_t)e.i0, 0);
        break;
      case AccEventKind::NameChanged:
        EmitObject(e.node, "PropertyChange", "accessible-name", 0, 0,
                   DBUS_TYPE_STRING, e.text.c_str());
        break;
      case AccEventKind::StateChanged:
      {
        // i0 = AccState bit; map a couple that matter for announcement.
        const char *det = "";
        if (e.i0 == (I64)ACC_FOCUSED) det = "focused";
        else if (e.i0 == (I64)ACC_SELECTED) det = "selected";
        else if (e.i0 == (I64)ACC_CHECKED) det = "checked";
        else if (e.i0 == (I64)ACC_EXPANDED) det = "expanded";
        if (det[0]) EmitObject(e.node, "StateChanged", det, (dbus_int32_t)e.i1, 0);
        break;
      }
      case AccEventKind::TextInserted:
        EmitObject(e.node, "TextChanged", "insert",
                   (dbus_int32_t)e.i0, (dbus_int32_t)e.i1);
        break;
      case AccEventKind::TextRemoved:
        EmitObject(e.node, "TextChanged", "delete",
                   (dbus_int32_t)e.i0, (dbus_int32_t)e.i1);
        break;
      case AccEventKind::SelectionChanged:
        EmitObject(e.node, "TextSelectionChanged", "", 0, 0);
        break;
      case AccEventKind::NodeAdded:
      case AccEventKind::NodeRemoved:
      {
        // children-changed is emitted on the parent.
        const AccNode *n = tree ? tree->Find(e.node) : nullptr;
        U64 parent = n ? n->parent : (tree ? tree->root : 0);
        const char *det = (e.kind == AccEventKind::NodeAdded) ? "add" : "remove";
        I64 idx = tree ? tree->IndexInParent(e.node) : -1;
        EmitObject(parent, "ChildrenChanged", det, (dbus_int32_t)idx, 0);
        break;
      }
      case AccEventKind::Announcement:
        // AT-SPI "Announcement" signal (politeness in detail1).
        EmitObject(tree ? tree->root : 0, "Announcement", "",
                   (dbus_int32_t)e.i0, 0, DBUS_TYPE_STRING, e.text.c_str());
        break;
      default:
        break;
    }
    dbus_connection_flush(bus);
  }

  // ---- message dispatch ----------------------------------------------------
  static DBusHandlerResult DispatchThunk(DBusConnection *c, DBusMessage *m, void *data)
  {
    return static_cast<AtSpiBridge *>(data)->Dispatch(c, m);
  }

  DBusHandlerResult Dispatch(DBusConnection *c, DBusMessage *m)
  {
    const char *iface = dbus_message_get_interface(m);
    const char *member = dbus_message_get_member(m);
    const char *path = dbus_message_get_path(m);
    if (!iface || !member) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;

    U64 id = IdForPath(path);
    const AccNode *node = tree ? tree->Find(id) : nullptr;

    DBusMessage *reply = nullptr;

    if (std::strcmp(iface, IFACE_INTROSPECT) == 0 &&
        std::strcmp(member, "Introspect") == 0)
    {
      reply = dbus_message_new_method_return(m);
      const char *xml = IntrospectXml();
      DBusMessageIter it; dbus_message_iter_init_append(reply, &it);
      AppendStr(&it, xml);
    }
    else if (std::strcmp(iface, IFACE_PROPERTIES) == 0)
    {
      reply = HandleProperties(m, node);
    }
    else if (std::strcmp(iface, IFACE_ACCESSIBLE) == 0)
    {
      reply = HandleAccessible(m, member, node, id);
    }
    else if (std::strcmp(iface, IFACE_APPLICATION) == 0)
    {
      reply = HandleApplication(m, member);
    }
    else if (std::strcmp(iface, IFACE_COMPONENT) == 0)
    {
      reply = HandleComponent(m, member, node);
    }
    else if (std::strcmp(iface, IFACE_TEXT) == 0)
    {
      reply = HandleText(m, member, node);
    }
    else if (std::strcmp(iface, IFACE_ACTION) == 0)
    {
      reply = HandleAction(m, member, node);
    }

    if (!reply)
      return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    dbus_connection_send(c, reply, nullptr);
    dbus_message_unref(reply);
    return DBUS_HANDLER_RESULT_HANDLED;
  }

  const char *IntrospectXml()
  {
    return
      "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" "
      "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
      "<node>\n"
      "  <interface name=\"org.a11y.atspi.Accessible\"/>\n"
      "  <interface name=\"org.a11y.atspi.Component\"/>\n"
      "  <interface name=\"org.a11y.atspi.Text\"/>\n"
      "  <interface name=\"org.a11y.atspi.Action\"/>\n"
      "  <interface name=\"org.a11y.atspi.Application\"/>\n"
      "  <interface name=\"org.freedesktop.DBus.Properties\"/>\n"
      "</node>\n";
  }

  // ---- Properties ----------------------------------------------------------
  void AppendVariantStr(DBusMessageIter *it, const char *s)
  {
    DBusMessageIter v;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "s", &v);
    AppendStr(&v, s);
    dbus_message_iter_close_container(it, &v);
  }
  void AppendVariantInt(DBusMessageIter *it, dbus_int32_t n)
  {
    DBusMessageIter v;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "i", &v);
    dbus_message_iter_append_basic(&v, DBUS_TYPE_INT32, &n);
    dbus_message_iter_close_container(it, &v);
  }
  void AppendVariantRef(DBusMessageIter *it, U64 id)
  {
    DBusMessageIter v;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "(so)", &v);
    AppendRef(&v, id);
    dbus_message_iter_close_container(it, &v);
  }

  // Write a property value (variant) by name for the given interface.
  bool AppendPropByName(DBusMessageIter *it, const char *iface, const char *prop,
                        const AccNode *node)
  {
    if (std::strcmp(iface, IFACE_ACCESSIBLE) == 0)
    {
      if (std::strcmp(prop, "Name") == 0) { AppendVariantStr(it, node ? node->name.c_str() : ""); return true; }
      if (std::strcmp(prop, "Description") == 0) { AppendVariantStr(it, node ? node->description.c_str() : ""); return true; }
      if (std::strcmp(prop, "Locale") == 0) { AppendVariantStr(it, "C"); return true; }
      if (std::strcmp(prop, "AccessibleId") == 0) { AppendVariantStr(it, ""); return true; }
      if (std::strcmp(prop, "ChildCount") == 0) { AppendVariantInt(it, node ? (dbus_int32_t)node->children.size() : 0); return true; }
      if (std::strcmp(prop, "Parent") == 0)
      {
        if (node && node->id == (tree ? tree->root : 0) && !parent_name.empty())
          { AppendVariantParentRef(it); return true; }
        AppendVariantRef(it, node ? node->parent : 0); return true;
      }
    }
    else if (std::strcmp(iface, IFACE_APPLICATION) == 0)
    {
      if (std::strcmp(prop, "ToolkitName") == 0) { AppendVariantStr(it, "Redactor"); return true; }
      if (std::strcmp(prop, "Version") == 0) { AppendVariantStr(it, "1.0"); return true; }
      if (std::strcmp(prop, "AtspiVersion") == 0) { AppendVariantStr(it, "2.1"); return true; }
      if (std::strcmp(prop, "Id") == 0) { AppendVariantInt(it, 0); return true; }
    }
    else if (std::strcmp(iface, IFACE_TEXT) == 0)
    {
      if (!node || !node->text) return false;
      if (std::strcmp(prop, "CharacterCount") == 0) { AppendVariantInt(it, (dbus_int32_t)node->text->CharacterCount()); return true; }
      if (std::strcmp(prop, "CaretOffset") == 0) { AppendVariantInt(it, (dbus_int32_t)node->text->CaretOffset()); return true; }
    }
    else if (std::strcmp(iface, IFACE_ACTION) == 0)
    {
      if (std::strcmp(prop, "NActions") == 0) { AppendVariantInt(it, node ? (dbus_int32_t)node->actions.size() : 0); return true; }
    }
    return false;
  }

  void AppendVariantParentRef(DBusMessageIter *it)
  {
    DBusMessageIter v;
    dbus_message_iter_open_container(it, DBUS_TYPE_VARIANT, "(so)", &v);
    AppendRefExplicit(&v, parent_name.c_str(), parent_path.c_str());
    dbus_message_iter_close_container(it, &v);
  }

  DBusMessage *HandleProperties(DBusMessage *m, const AccNode *node)
  {
    const char *member = dbus_message_get_member(m);
    DBusError err; dbus_error_init(&err);

    if (std::strcmp(member, "Get") == 0)
    {
      const char *iface = nullptr, *prop = nullptr;
      if (!dbus_message_get_args(m, &err, DBUS_TYPE_STRING, &iface,
                                 DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID))
      { dbus_error_free(&err); return nullptr; }
      DBusMessage *reply = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(reply, &it);
      if (!AppendPropByName(&it, iface, prop, node))
      {
        dbus_message_unref(reply);
        return dbus_message_new_error(m, "org.freedesktop.DBus.Error.InvalidArgs", "no such property");
      }
      return reply;
    }
    if (std::strcmp(member, "GetAll") == 0)
    {
      const char *iface = nullptr;
      if (!dbus_message_get_args(m, &err, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID))
      { dbus_error_free(&err); return nullptr; }
      DBusMessage *reply = dbus_message_new_method_return(m);
      DBusMessageIter it, arr;
      dbus_message_iter_init_append(reply, &it);
      dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &arr);
      auto emit = [&](const char *name) {
        DBusMessageIter e;
        dbus_message_iter_open_container(&arr, DBUS_TYPE_DICT_ENTRY, nullptr, &e);
        AppendStr(&e, name);
        AppendPropByName(&e, iface, name, node);
        dbus_message_iter_close_container(&arr, &e);
      };
      if (std::strcmp(iface, IFACE_ACCESSIBLE) == 0)
      { emit("Name"); emit("Description"); emit("Parent"); emit("ChildCount"); emit("Locale"); }
      else if (std::strcmp(iface, IFACE_APPLICATION) == 0)
      { emit("ToolkitName"); emit("Version"); emit("AtspiVersion"); emit("Id"); }
      else if (std::strcmp(iface, IFACE_TEXT) == 0 && node && node->text)
      { emit("CharacterCount"); emit("CaretOffset"); }
      else if (std::strcmp(iface, IFACE_ACTION) == 0 && node && !node->actions.empty())
      { emit("NActions"); }
      dbus_message_iter_close_container(&it, &arr);
      return reply;
    }
    dbus_error_free(&err);
    return nullptr;
  }

  // ---- Accessible ----------------------------------------------------------
  DBusMessage *HandleAccessible(DBusMessage *m, const char *member,
                                const AccNode *node, U64 id)
  {
    if (std::strcmp(member, "GetRole") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r, &it);
      dbus_uint32_t role = RoleToAtspi(node ? node->role : AccRole::Unknown);
      dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &role);
      return r;
    }
    if (std::strcmp(member, "GetRoleName") == 0 ||
        std::strcmp(member, "GetLocalizedRoleName") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r, &it);
      AppendStr(&it, RoleName(node ? node->role : AccRole::Unknown));
      return r;
    }
    if (std::strcmp(member, "GetState") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it, arr; dbus_message_iter_init_append(r, &it);
      dbus_uint32_t words[2] = {0, 0};
      if (node) StateSet(*node, words);
      dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "u", &arr);
      dbus_message_iter_append_basic(&arr, DBUS_TYPE_UINT32, &words[0]);
      dbus_message_iter_append_basic(&arr, DBUS_TYPE_UINT32, &words[1]);
      dbus_message_iter_close_container(&it, &arr);
      return r;
    }
    if (std::strcmp(member, "GetChildCount") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r, &it);
      dbus_int32_t n = node ? (dbus_int32_t)node->children.size() : 0;
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &n);
      return r;
    }
    if (std::strcmp(member, "GetChildAtIndex") == 0)
    {
      DBusError err; dbus_error_init(&err);
      dbus_int32_t idx = 0;
      dbus_message_get_args(m, &err, DBUS_TYPE_INT32, &idx, DBUS_TYPE_INVALID);
      dbus_error_free(&err);
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r, &it);
      U64 child = 0;
      if (node && idx >= 0 && (UZ)idx < node->children.size()) child = node->children[idx];
      AppendRef(&it, child);
      return r;
    }
    if (std::strcmp(member, "GetChildren") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it, arr; dbus_message_iter_init_append(r, &it);
      dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "(so)", &arr);
      if (node) for (U64 c : node->children) AppendRef(&arr, c);
      dbus_message_iter_close_container(&it, &arr);
      return r;
    }
    if (std::strcmp(member, "GetIndexInParent") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r, &it);
      dbus_int32_t idx = tree ? (dbus_int32_t)tree->IndexInParent(id) : -1;
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &idx);
      return r;
    }
    if (std::strcmp(member, "GetApplication") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r, &it);
      AppendRef(&it, tree ? tree->root : 0);
      return r;
    }
    if (std::strcmp(member, "GetInterfaces") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it, arr; dbus_message_iter_init_append(r, &it);
      dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &arr);
      AppendStr(&arr, IFACE_ACCESSIBLE);
      AppendStr(&arr, IFACE_COMPONENT);
      if (node && (node->id == (tree ? tree->root : 0))) AppendStr(&arr, IFACE_APPLICATION);
      if (node && node->text) AppendStr(&arr, IFACE_TEXT);
      if (node && !node->actions.empty()) AppendStr(&arr, IFACE_ACTION);
      dbus_message_iter_close_container(&it, &arr);
      return r;
    }
    if (std::strcmp(member, "GetAttributes") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it, arr; dbus_message_iter_init_append(r, &it);
      dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{ss}", &arr);
      dbus_message_iter_close_container(&it, &arr);
      return r;
    }
    if (std::strcmp(member, "GetRelationSet") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it, arr; dbus_message_iter_init_append(r, &it);
      dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "(ua(so))", &arr);
      dbus_message_iter_close_container(&it, &arr);
      return r;
    }
    return nullptr;
  }

  DBusMessage *HandleApplication(DBusMessage *m, const char *member)
  {
    if (std::strcmp(member, "GetLocale") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r, &it);
      AppendStr(&it, "C");
      return r;
    }
    if (std::strcmp(member, "RegisterEventListener") == 0 ||
        std::strcmp(member, "DeregisterEventListener") == 0)
      return dbus_message_new_method_return(m);
    return nullptr;
  }

  // ---- Component -----------------------------------------------------------
  DBusMessage *HandleComponent(DBusMessage *m, const char *member, const AccNode *node)
  {
    if (std::strcmp(member, "GetExtents") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it, st; dbus_message_iter_init_append(r, &it);
      dbus_message_iter_open_container(&it, DBUS_TYPE_STRUCT, nullptr, &st);
      dbus_int32_t v[4] = {0,0,0,0};
      if (node) { v[0]=(dbus_int32_t)node->bounds.x; v[1]=(dbus_int32_t)node->bounds.y;
                  v[2]=(dbus_int32_t)node->bounds.w; v[3]=(dbus_int32_t)node->bounds.h; }
      for (int i=0;i<4;i++) dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &v[i]);
      dbus_message_iter_close_container(&it, &st);
      return r;
    }
    if (std::strcmp(member, "GetPosition") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it, st; dbus_message_iter_init_append(r, &it);
      dbus_message_iter_open_container(&it, DBUS_TYPE_STRUCT, nullptr, &st);
      dbus_int32_t x = node ? (dbus_int32_t)node->bounds.x : 0;
      dbus_int32_t y = node ? (dbus_int32_t)node->bounds.y : 0;
      dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &x);
      dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &y);
      dbus_message_iter_close_container(&it, &st);
      return r;
    }
    if (std::strcmp(member, "GetSize") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it, st; dbus_message_iter_init_append(r, &it);
      dbus_message_iter_open_container(&it, DBUS_TYPE_STRUCT, nullptr, &st);
      dbus_int32_t w = node ? (dbus_int32_t)node->bounds.w : 0;
      dbus_int32_t h = node ? (dbus_int32_t)node->bounds.h : 0;
      dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &w);
      dbus_message_iter_append_basic(&st, DBUS_TYPE_INT32, &h);
      dbus_message_iter_close_container(&it, &st);
      return r;
    }
    if (std::strcmp(member, "GetLayer") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r, &it);
      dbus_uint32_t layer = 3; // ATSPI_LAYER_WIDGET
      dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &layer);
      return r;
    }
    if (std::strcmp(member, "Contains") == 0)
    {
      DBusError err; dbus_error_init(&err);
      dbus_int32_t x=0,y=0; dbus_uint32_t ct=0;
      dbus_message_get_args(m,&err,DBUS_TYPE_INT32,&x,DBUS_TYPE_INT32,&y,DBUS_TYPE_UINT32,&ct,DBUS_TYPE_INVALID);
      dbus_error_free(&err);
      bool in = false;
      if (node) { const AccRect &b=node->bounds; in = x>=b.x && y>=b.y && x<b.x+b.w && y<b.y+b.h; }
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      dbus_bool_t bb = in; dbus_message_iter_append_basic(&it, DBUS_TYPE_BOOLEAN, &bb);
      return r;
    }
    if (std::strcmp(member, "GrabFocus") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      dbus_bool_t ok = FALSE; dbus_message_iter_append_basic(&it, DBUS_TYPE_BOOLEAN, &ok);
      return r;
    }
    return nullptr;
  }

  // ---- Text ----------------------------------------------------------------
  DBusMessage *HandleText(DBusMessage *m, const char *member, const AccNode *node)
  {
    if (!node || !node->text) return nullptr;
    AccTextProvider *T = node->text;
    DBusError err; dbus_error_init(&err);

    if (std::strcmp(member, "GetText") == 0)
    {
      dbus_int32_t start=0,end=0;
      dbus_message_get_args(m,&err,DBUS_TYPE_INT32,&start,DBUS_TYPE_INT32,&end,DBUS_TYPE_INVALID);
      dbus_error_free(&err);
      std::string s = T->GetText(start, end);
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      AppendStr(&it, s.c_str());
      return r;
    }
    if (std::strcmp(member, "GetCaretOffset") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      dbus_int32_t c = (dbus_int32_t)T->CaretOffset();
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &c);
      return r;
    }
    if (std::strcmp(member, "GetCharacterCount") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      dbus_int32_t c = (dbus_int32_t)T->CharacterCount();
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &c);
      return r;
    }
    if (std::strcmp(member, "SetCaretOffset") == 0)
    {
      dbus_int32_t off=0;
      dbus_message_get_args(m,&err,DBUS_TYPE_INT32,&off,DBUS_TYPE_INVALID);
      dbus_error_free(&err);
      bool ok = T->SetCaretOffset(off);
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      dbus_bool_t bb = ok; dbus_message_iter_append_basic(&it, DBUS_TYPE_BOOLEAN, &bb);
      return r;
    }
    // GetStringAtOffset(i offset, u granularity) -> (s start end)
    if (std::strcmp(member, "GetStringAtOffset") == 0)
    {
      dbus_int32_t off=0; dbus_uint32_t gran=0;
      dbus_message_get_args(m,&err,DBUS_TYPE_INT32,&off,DBUS_TYPE_UINT32,&gran,DBUS_TYPE_INVALID);
      dbus_error_free(&err);
      I64 s=0,e=0; AccTextProvider::Granularity g = MapGran(gran);
      T->RangeAtOffset(off, g, &s, &e);
      std::string str = T->GetText(s, e);
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      AppendStr(&it, str.c_str());
      dbus_int32_t si=(dbus_int32_t)s, ei=(dbus_int32_t)e;
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &si);
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &ei);
      return r;
    }
    // GetTextAtOffset(i offset, u type) -> (s start end)  [legacy]
    if (std::strcmp(member, "GetTextAtOffset") == 0)
    {
      dbus_int32_t off=0; dbus_uint32_t type=0;
      dbus_message_get_args(m,&err,DBUS_TYPE_INT32,&off,DBUS_TYPE_UINT32,&type,DBUS_TYPE_INVALID);
      dbus_error_free(&err);
      // legacy BOUNDARY types: 0 char,1 word start,2 word end,3 sentence start,
      // 4 sentence end,5 line start,6 line end. Map to our granularity.
      AccTextProvider::Granularity g = AccTextProvider::GRAN_CHAR;
      if (type==1||type==2) g = AccTextProvider::GRAN_WORD;
      else if (type==5||type==6) g = AccTextProvider::GRAN_LINE;
      I64 s=0,e=0; T->RangeAtOffset(off, g, &s, &e);
      std::string str = T->GetText(s, e);
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      AppendStr(&it, str.c_str());
      dbus_int32_t si=(dbus_int32_t)s, ei=(dbus_int32_t)e;
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &si);
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &ei);
      return r;
    }
    if (std::strcmp(member, "GetCharacterAtOffset") == 0)
    {
      dbus_int32_t off=0;
      dbus_message_get_args(m,&err,DBUS_TYPE_INT32,&off,DBUS_TYPE_INVALID);
      dbus_error_free(&err);
      std::string s = T->GetText(off, off+1);
      dbus_int32_t ch = s.empty() ? 0 : (unsigned char)s[0];
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &ch);
      return r;
    }
    if (std::strcmp(member, "GetNSelections") == 0)
    {
      I64 s=0,e=0; T->GetSelection(&s,&e);
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      dbus_int32_t n = (s!=e) ? 1 : 0;
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &n);
      return r;
    }
    if (std::strcmp(member, "GetSelection") == 0)
    {
      I64 s=0,e=0; T->GetSelection(&s,&e);
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      dbus_int32_t si=(dbus_int32_t)s, ei=(dbus_int32_t)e;
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &si);
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &ei);
      return r;
    }
    if (std::strcmp(member, "AddSelection") == 0 || std::strcmp(member, "SetSelection") == 0)
    {
      dbus_int32_t a=0,b=0,c=0;
      // AddSelection(i,i); SetSelection(i,i,i)
      if (std::strcmp(member,"SetSelection")==0)
        dbus_message_get_args(m,&err,DBUS_TYPE_INT32,&a,DBUS_TYPE_INT32,&b,DBUS_TYPE_INT32,&c,DBUS_TYPE_INVALID);
      else
        dbus_message_get_args(m,&err,DBUS_TYPE_INT32,&a,DBUS_TYPE_INT32,&b,DBUS_TYPE_INVALID);
      dbus_error_free(&err);
      bool ok;
      if (std::strcmp(member,"SetSelection")==0) ok = T->SetSelection(b,c);
      else ok = T->SetSelection(a,b);
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      dbus_bool_t bb = ok; dbus_message_iter_append_basic(&it, DBUS_TYPE_BOOLEAN, &bb);
      return r;
    }
    return nullptr;
  }

  static AccTextProvider::Granularity MapGran(dbus_uint32_t g)
  {
    switch (g)
    {
      case GRAN_ATSPI_WORD: return AccTextProvider::GRAN_WORD;
      case GRAN_ATSPI_LINE: return AccTextProvider::GRAN_LINE;
      case GRAN_ATSPI_PARAGRAPH: return AccTextProvider::GRAN_PARAGRAPH;
      default: return AccTextProvider::GRAN_CHAR;
    }
  }

  // ---- Action --------------------------------------------------------------
  DBusMessage *HandleAction(DBusMessage *m, const char *member, const AccNode *node)
  {
    if (!node) return nullptr;
    if (std::strcmp(member, "GetNActions") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      dbus_int32_t n = (dbus_int32_t)node->actions.size();
      dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &n);
      return r;
    }
    if (std::strcmp(member, "GetName") == 0 || std::strcmp(member, "GetLocalizedName") == 0)
    {
      DBusError err; dbus_error_init(&err);
      dbus_int32_t idx=0; dbus_message_get_args(m,&err,DBUS_TYPE_INT32,&idx,DBUS_TYPE_INVALID);
      dbus_error_free(&err);
      const char *name = (idx>=0 && (UZ)idx<node->actions.size()) ? node->actions[idx].c_str() : "";
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      AppendStr(&it, name);
      return r;
    }
    if (std::strcmp(member, "GetDescription") == 0 || std::strcmp(member, "GetKeyBinding") == 0)
    {
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      AppendStr(&it, "");
      return r;
    }
    if (std::strcmp(member, "DoAction") == 0)
    {
      DBusError err; dbus_error_init(&err);
      dbus_int32_t idx=0; dbus_message_get_args(m,&err,DBUS_TYPE_INT32,&idx,DBUS_TYPE_INVALID);
      dbus_error_free(&err);
      bool ok = false;
      if (do_action && idx>=0 && (UZ)idx<node->actions.size())
        ok = do_action(node->id, node->action_cookie, (int)idx, do_action_ud);
      DBusMessage *r = dbus_message_new_method_return(m);
      DBusMessageIter it; dbus_message_iter_init_append(r,&it);
      dbus_bool_t bb = ok; dbus_message_iter_append_basic(&it, DBUS_TYPE_BOOLEAN, &bb);
      return r;
    }
    return nullptr;
  }

  // Action callback, set by the integration so DoAction can run a command.
  bool (*do_action)(U64 node, U64 cookie, int action, void *ud) = nullptr;
  void *do_action_ud = nullptr;
};

} // namespace

Box<A11yBridge> A11yCreateAtSpi(std::string app_name)
{
  Box<AtSpiBridge> b = Box<AtSpiBridge>::Make(std::move(app_name));
  if (!b->Start()) return Box<A11yBridge>();
  return Box<A11yBridge>(static_cast<A11yBridge *>(b.Release()));
}

#else  // not Linux / AT-SPI disabled

Box<A11yBridge> A11yCreateAtSpi(std::string)
{
  return Box<A11yBridge>();
}

#endif
