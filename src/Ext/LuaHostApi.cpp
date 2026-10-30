#include "LuaHostApi.hpp"
#include "Notify.hpp"
#include "UmkaHostApi.hpp"
#include "Doctor/Doctor.hpp"
#include "UI/DeclarativeUi.hpp"
#include "TextEngine/Buffer.hpp"
#include "GitHost.hpp"
#include "GithubHost.hpp"
#include "TaskHost.hpp"
#include "SqliteHostApi.hpp"
#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdlib>

extern "C" {
#include "lua.h"
#include "lualib.h"
#include "lauxlib.h"
}

namespace LuaHostApi {

// What the host functions work on during a call (see LuaHostApi::CallState).
static CallState g_call;

CallState SwapCallState(CallState next)
{
  CallState previous = std::move(g_call);
  g_call = std::move(next);
  return previous;
}

void SetActiveRunner(WeakRef<LuaRunner> runner)
{
  g_call.active_runner = runner;
  // Lets ui.getInputText / setInputText find this plugin's panel inputs outside a panel call.
  RefCnt<LuaRunner> active = g_call.active_runner.Lock();
  UmkaHostApi::SetActiveLuaPlugin(active ? active->plugin_name : "");
  if (active && !active->plugin_name.empty()) {
    UmkaHostApi::RegisterLuaRunner(active->plugin_name, runner);
  }
}

WeakRef<LuaRunner> GetActiveRunner()
{
  return g_call.active_runner;
}

void SetShowModalFn(std::function<void(RedactorWindow *, DeclarativeWidget, WeakRef<LuaRunner>, std::string)> show_modal)
{
  g_call.show_modal_fn = std::move(show_modal);
}

void SetShowQuickPickFn(std::function<void(RedactorWindow *, std::vector<UmkaHostApi::QuickPickItem>, std::string, WeakRef<LuaRunner>, std::string)> show_quick_pick)
{
  g_call.show_quick_pick_fn = std::move(show_quick_pick);
}

// ==================== commands module ====================

static int Lua_LogMessage(lua_State *L)
{
  const char *msg = luaL_optstring(L, 1, "");
  Doctor::LogInfo("[LuaPlugin] %s", msg);
  return 0;
}

static int Lua_NotifyInfo(lua_State *L)
{
  const char *title = luaL_optstring(L, 1, "");
  const char *msg = luaL_optstring(L, 2, "");
  Doctor::LogInfo("[LuaPlugin] %s: %s", title, msg);
  ExtNotify::Send(ExtNotify::Level::INFO, title, msg);
  return 0;
}

static int Lua_NotifyWarning(lua_State *L)
{
  const char *title = luaL_optstring(L, 1, "");
  const char *msg = luaL_optstring(L, 2, "");
  Doctor::LogWarning("[LuaPlugin] %s: %s", title, msg);
  ExtNotify::Send(ExtNotify::Level::WARN, title, msg);
  return 0;
}

static int Lua_NotifyError(lua_State *L)
{
  const char *title = luaL_optstring(L, 1, "");
  const char *msg = luaL_optstring(L, 2, "");
  Doctor::LogError("[LuaPlugin] %s: %s", title, msg);
  ExtNotify::Send(ExtNotify::Level::FAILED, title, msg);
  return 0;
}

static const luaL_Reg commands_funcs[] = {
  {"logMessage", Lua_LogMessage},
  {"notifyInfo", Lua_NotifyInfo},
  {"notifyWarning", Lua_NotifyWarning},
  {"notifyError", Lua_NotifyError},
  {nullptr, nullptr}
};

static int luaopen_commands(lua_State *L)
{
  luaL_newlib(L, commands_funcs);
  return 1;
}

bool RegisterCommandsModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.commands", luaopen_commands, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "commands", luaopen_commands, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== editor module ====================

static int Lua_GetText(lua_State *L)
{
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  std::string text = buf ? buf->GetRange(buf->GetWholeRange()) : "";
  lua_pushlstring(L, text.data(), text.size());
  return 1;
}

static int Lua_GetLineCount(lua_State *L)
{
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  lua_pushinteger(L, buf ? (lua_Integer)buf->lines.size() : 0);
  return 1;
}

static int Lua_GetLine(lua_State *L)
{
  int line = (int)luaL_checkinteger(L, 1);
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  if (buf && line >= 0 && line < (int)buf->lines.size()) {
    lua_pushlstring(L, buf->lines[line].data.data(), buf->lines[line].data.size());
  } else {
    lua_pushstring(L, "");
  }
  return 1;
}

static int Lua_GetCursorLine(lua_State *L)
{
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  lua_pushinteger(L, buf ? UmkaHostApi::GetCursorA().line : 0);
  return 1;
}

static int Lua_GetCursorCol(lua_State *L)
{
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  lua_pushinteger(L, buf ? UmkaHostApi::GetCursorA().column : 0);
  return 1;
}

static int Lua_HasSelection(lua_State *L)
{
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  bool has = buf && !Buffer::CursorsEqual(UmkaHostApi::GetCursorA(), UmkaHostApi::GetCursorB());
  lua_pushboolean(L, has ? 1 : 0);
  return 1;
}

static int Lua_GetSelectionText(lua_State *L)
{
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  BufferCurs a = UmkaHostApi::GetCursorA(), b = UmkaHostApi::GetCursorB();
  std::string text;
  if (buf && !Buffer::CursorsEqual(a, b)) {
    text = buf->GetRange({std::min(a, b), std::max(a, b)});
  }
  lua_pushlstring(L, text.data(), text.size());
  return 1;
}

static int Lua_InsertText(lua_State *L)
{
  int line = (int)luaL_checkinteger(L, 1);
  int col = (int)luaL_checkinteger(L, 2);
  const char *text = luaL_checkstring(L, 3);
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  if (buf) {
    BufferCurs pos{line, col};
    UmkaHostApi::ApplyEdits({{pos, pos, text ? text : ""}});
    lua_pushboolean(L, 1);
  } else {
    lua_pushboolean(L, 0);
  }
  return 1;
}

static int Lua_Remove(lua_State *L)
{
  int from_line = (int)luaL_checkinteger(L, 1);
  int from_col = (int)luaL_checkinteger(L, 2);
  int to_line = (int)luaL_checkinteger(L, 3);
  int to_col = (int)luaL_checkinteger(L, 4);
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  if (buf) {
    UmkaHostApi::ApplyEdits({{{from_line, from_col}, {to_line, to_col}, ""}});
    lua_pushboolean(L, 1);
  } else {
    lua_pushboolean(L, 0);
  }
  return 1;
}

static int Lua_ReplaceSelection(lua_State *L)
{
  const char *text = luaL_checkstring(L, 1);
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  BufferCurs a = UmkaHostApi::GetCursorA(), b = UmkaHostApi::GetCursorB();
  bool has = buf && !Buffer::CursorsEqual(a, b);
  if (has) {
    UmkaHostApi::ApplyEdits({{std::min(a, b), std::max(a, b), text ? text : ""}});
  }
  lua_pushboolean(L, has ? 1 : 0);
  return 1;
}

static int Lua_OpenFile(lua_State *L)
{
  const char *path = luaL_checkstring(L, 1);
  UmkaHostApi::RequestOpenFile(path ? path : "");
  return 0;
}

static int Lua_NewBuffer(lua_State *L)
{
  const char *content = luaL_checkstring(L, 1);
  UmkaHostApi::RequestNewBuffer(content ? content : "");
  return 0;
}

static int Lua_OpenDiff(lua_State *L)
{
  const char *title = luaL_checkstring(L, 1);
  const char *patch = luaL_checkstring(L, 2);
  UmkaHostApi::RequestOpenDiff(title ? title : "", patch ? patch : "");
  return 0;
}

static int Lua_GetFilePath(lua_State *L)
{
  std::string path = UmkaHostApi::GetEditorFilePath();
  lua_pushlstring(L, path.data(), path.size());
  return 1;
}

static int Lua_GetLanguage(lua_State *L)
{
  std::string lang = UmkaHostApi::GetEditorLanguage();
  lua_pushlstring(L, lang.data(), lang.size());
  return 1;
}

static int Lua_IsDirty(lua_State *L)
{
  lua_pushboolean(L, UmkaHostApi::GetEditorIsDirty() ? 1 : 0);
  return 1;
}

static int Lua_Save(lua_State *L)
{
  lua_pushboolean(L, UmkaHostApi::SaveActiveEditor() ? 1 : 0);
  return 1;
}

static int Lua_SetCursor(lua_State *L)
{
  int line = (int)luaL_checkinteger(L, 1);
  int col = (int)luaL_checkinteger(L, 2);
  bool ok = UmkaHostApi::SetEditorSelection(BufferCurs{line, col}, BufferCurs{line, col});
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_SetSelection(lua_State *L)
{
  int from_line = (int)luaL_checkinteger(L, 1);
  int from_col = (int)luaL_checkinteger(L, 2);
  int to_line = (int)luaL_checkinteger(L, 3);
  int to_col = (int)luaL_checkinteger(L, 4);
  bool ok = UmkaHostApi::SetEditorSelection(BufferCurs{from_line, from_col}, BufferCurs{to_line, to_col});
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_OpenTable(lua_State *L)
{
  const char *title = luaL_checkstring(L, 1);
  const char *csv = luaL_checkstring(L, 2);
  bool ok = UmkaHostApi::RequestOpenTable(title ? title : "", csv ? csv : "");
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static const luaL_Reg editor_funcs[] = {
  {"getText", Lua_GetText},
  {"getLineCount", Lua_GetLineCount},
  {"getLine", Lua_GetLine},
  {"getCursorLine", Lua_GetCursorLine},
  {"getCursorCol", Lua_GetCursorCol},
  {"hasSelection", Lua_HasSelection},
  {"getSelectionText", Lua_GetSelectionText},
  {"insertText", Lua_InsertText},
  {"remove", Lua_Remove},
  {"replaceSelection", Lua_ReplaceSelection},
  {"openFile", Lua_OpenFile},
  {"newBuffer", Lua_NewBuffer},
  {"openTable", Lua_OpenTable},
  {"open_table", Lua_OpenTable},
  {"openDiff", Lua_OpenDiff},
  {"getFilePath", Lua_GetFilePath},
  {"getLanguage", Lua_GetLanguage},
  {"isDirty", Lua_IsDirty},
  {"save", Lua_Save},
  {"setCursor", Lua_SetCursor},
  {"setSelection", Lua_SetSelection},
  {nullptr, nullptr}
};

static int luaopen_editor(lua_State *L)
{
  luaL_newlib(L, editor_funcs);
  return 1;
}

bool RegisterEditorModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.editor", luaopen_editor, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "editor", luaopen_editor, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== ui module ====================

struct LuaCallbackRef {
  WeakRef<LuaRunner> runner;
  int ref = LUA_NOREF;

  LuaCallbackRef(WeakRef<LuaRunner> in_runner, int in_ref)
    : runner(std::move(in_runner)), ref(in_ref) {}

  ~LuaCallbackRef() {
    if (ref != LUA_NOREF && ref != LUA_REFNIL) {
      if (RefCnt<LuaRunner> r = runner.Lock()) {
        if (r->L) {
          luaL_unref(r->L, LUA_REGISTRYINDEX, ref);
        }
      }
    }
  }

  LuaCallbackRef(const LuaCallbackRef &) = delete;
  LuaCallbackRef &operator=(const LuaCallbackRef &) = delete;
  LuaCallbackRef(LuaCallbackRef &&other) noexcept
    : runner(std::move(other.runner)), ref(other.ref) {
    other.ref = LUA_NOREF;
  }
  LuaCallbackRef &operator=(LuaCallbackRef &&other) noexcept {
    if (this != &other) {
      if (ref != LUA_NOREF && ref != LUA_REFNIL) {
        if (RefCnt<LuaRunner> r = runner.Lock()) {
          if (r->L) luaL_unref(r->L, LUA_REGISTRYINDEX, ref);
        }
      }
      runner = std::move(other.runner);
      ref = other.ref;
      other.ref = LUA_NOREF;
    }
    return *this;
  }

  void Invoke(const std::string &id, const std::string &arg) {
    RefCnt<LuaRunner> r = runner.Lock();
    if (!r || !r->L || ref == LUA_NOREF || ref == LUA_REFNIL) return;

    lua_State *L = r->L;
    r->ArmDeadline();

    auto prev_runner = LuaHostApi::GetActiveRunner();
    LuaHostApi::SetActiveRunner(runner);

    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    if (!lua_isfunction(L, -1)) {
      lua_pop(L, 1);
      LuaHostApi::SetActiveRunner(prev_runner);
      return;
    }

    lua_pushlstring(L, id.data(), id.size());
    lua_pushlstring(L, arg.data(), arg.size());

    int rc = lua_pcall(L, 2, 0, 0);
    if (rc != LUA_OK) {
      const char *err = lua_tostring(L, -1);
      r->last_error = err ? err : "runtime error";
      Doctor::LogError("Lua closure callback failed: %s", r->last_error.c_str());
      lua_pop(L, 1);
    }

    LuaHostApi::SetActiveRunner(prev_runner);
  }
};

static RefCnt<LuaRunner> GetCurrentRunner(lua_State *L)
{
  if (auto r = g_call.active_runner.Lock()) return r;
  LuaRunner *raw = *static_cast<LuaRunner **>(lua_getextraspace(L));
  if (raw) {
    if (auto r = raw->self_ref.Lock()) return r;
  }
  return {};
}

static DeclarativeWidget ParseLuaWidget(lua_State *L, int idx, const RefCnt<LuaRunner> &in_runner = {}, int depth = 0)
{
  if (depth >= DeclarativeUiRenderer::MAX_NESTING_DEPTH) return {};

  int abs_idx = lua_absindex(L, idx);
  if (lua_isstring(L, abs_idx)) {
    return DeclarativeWidget::Text(lua_tostring(L, abs_idx));
  }
  if (!lua_istable(L, abs_idx)) {
    return {};
  }

  RefCnt<LuaRunner> runner = in_runner ? in_runner : GetCurrentRunner(L);

  auto get_str_field = [&](const std::initializer_list<const char *> &keys) -> std::string {
    for (const char *k : keys) {
      lua_getfield(L, abs_idx, k);
      if (lua_isstring(L, -1)) {
        std::string s = lua_tostring(L, -1);
        lua_pop(L, 1);
        return s;
      }
      lua_pop(L, 1);
    }
    return "";
  };

  auto get_num_field = [&](const std::initializer_list<const char *> &keys, double def = 0.0) -> double {
    for (const char *k : keys) {
      lua_getfield(L, abs_idx, k);
      if (lua_isnumber(L, -1)) {
        double v = lua_tonumber(L, -1);
        lua_pop(L, 1);
        return v;
      }
      lua_pop(L, 1);
    }
    return def;
  };

  auto get_color_field = [&](const std::initializer_list<const char *> &keys, uint32_t def = 0) -> uint32_t {
    for (const char *k : keys) {
      lua_getfield(L, abs_idx, k);
      if (lua_isinteger(L, -1) || lua_isnumber(L, -1)) {
        uint32_t v = (uint32_t)lua_tointeger(L, -1);
        lua_pop(L, 1);
        return v;
      }
      lua_pop(L, 1);
    }
    return def;
  };

  auto get_func_ref = [&](const std::initializer_list<const char *> &keys) -> RefCnt<LuaCallbackRef> {
    for (const char *k : keys) {
      lua_getfield(L, abs_idx, k);
      if (lua_isfunction(L, -1)) {
        WeakRef<LuaRunner> weak = runner ? runner->self_ref : g_call.active_runner;
        if (!weak.Lock() && runner) weak = runner;
        int ref = luaL_ref(L, LUA_REGISTRYINDEX);
        return RefCnt<LuaCallbackRef>::Make(std::move(weak), ref);
      }
      lua_pop(L, 1);
    }
    return {};
  };

  std::string kind_str = get_str_field({"kind", "type"});
  std::string norm_kind;
  for (char c : kind_str) {
    if (c != '_' && c != '-') norm_kind += (char)std::tolower((unsigned char)c);
  }

  WidgetKind kind = WidgetKind::CONTAINER;
  if (!norm_kind.empty()) {
    if (norm_kind == "button" || norm_kind == "btn") kind = WidgetKind::BUTTON;
    else if (norm_kind == "text" || norm_kind == "label") kind = WidgetKind::TEXT;
    else if (norm_kind == "markdown" || norm_kind == "md") kind = WidgetKind::MARKDOWN;
    else if (norm_kind == "row") kind = WidgetKind::ROW;
    else if (norm_kind == "column" || norm_kind == "col") kind = WidgetKind::COLUMN;
    else if (norm_kind == "modal" || norm_kind == "dialog") kind = WidgetKind::MODAL;
    else if (norm_kind == "textinput" || norm_kind == "input") kind = WidgetKind::TEXT_INPUT;
    else if (norm_kind == "gap") kind = WidgetKind::GAP;
    else if (norm_kind == "spacer" || norm_kind == "spring") kind = WidgetKind::SPACER;
    else if (norm_kind == "icon" || norm_kind == "image") kind = WidgetKind::ICON;
    else kind = WidgetKind::CONTAINER;
  } else {
    lua_getfield(L, abs_idx, "onClick");
    bool has_click = lua_isfunction(L, -1);
    lua_pop(L, 1);
    if (!has_click) {
      lua_getfield(L, abs_idx, "on_click");
      has_click = lua_isfunction(L, -1);
      lua_pop(L, 1);
    }

    lua_getfield(L, abs_idx, "onChange");
    bool has_change = lua_isfunction(L, -1);
    lua_pop(L, 1);
    if (!has_change) {
      lua_getfield(L, abs_idx, "on_change");
      has_change = lua_isfunction(L, -1);
      lua_pop(L, 1);
    }

    lua_getfield(L, abs_idx, "placeholder");
    bool has_ph = lua_isstring(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, abs_idx, "title");
    bool has_title = lua_isstring(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, abs_idx, "children");
    bool has_children = lua_istable(L, -1);
    lua_pop(L, 1);

    if (has_click) kind = WidgetKind::BUTTON;
    else if (has_change || has_ph) kind = WidgetKind::TEXT_INPUT;
    else if (has_title) kind = WidgetKind::MODAL;
    else if (has_children) kind = WidgetKind::COLUMN;
    else if (!get_str_field({"text", "label", "content"}).empty()) kind = WidgetKind::TEXT;
    else kind = WidgetKind::CONTAINER;
  }

  WidgetStyle style;
  lua_getfield(L, abs_idx, "width");
  if (lua_isnil(L, -1)) {
    lua_pop(L, 1);
    lua_getfield(L, abs_idx, "w");
  }
  if (lua_isnumber(L, -1)) {
    style.width = Dimension::Px((float)lua_tonumber(L, -1));
  } else if (lua_isstring(L, -1)) {
    std::string ws = lua_tostring(L, -1);
    if (!ws.empty() && ws.back() == '%') {
      style.width = Dimension::Percent((float)atof(ws.c_str()) / 100.0f);
    } else if (ws == "auto") {
      style.width = Dimension::Auto();
    }
  }
  lua_pop(L, 1);

  lua_getfield(L, abs_idx, "height");
  if (lua_isnil(L, -1)) {
    lua_pop(L, 1);
    lua_getfield(L, abs_idx, "h");
  }
  if (lua_isnumber(L, -1)) {
    style.height = Dimension::Px((float)lua_tonumber(L, -1));
  } else if (lua_isstring(L, -1)) {
    std::string hs = lua_tostring(L, -1);
    if (!hs.empty() && hs.back() == '%') {
      style.height = Dimension::Percent((float)atof(hs.c_str()) / 100.0f);
    } else if (hs == "auto") {
      style.height = Dimension::Auto();
    }
  }
  lua_pop(L, 1);

  style.padding_x = (float)get_num_field({"padding_x", "paddingX", "padding"}, 0.0);
  style.padding_y = (float)get_num_field({"padding_y", "paddingY", "padding"}, 0.0);
  style.align_x = (float)get_num_field({"align_x", "alignX"}, 0.0);
  style.align_y = (float)get_num_field({"align_y", "alignY"}, 0.0);
  style.background_color = get_color_field({"background_color", "backgroundColor", "bg"}, 0);
  style.border_color = get_color_field({"border_color", "borderColor", "border"}, 0);
  style.text_color = get_color_field({"text_color", "textColor", "color"}, 0xFFFFFFFF);
  std::string font = get_str_field({"font"});
  if (!font.empty()) style.font = font;
  style.font_size = (float)get_num_field({"font_size", "fontSize", "size"}, 13.0);

  DeclarativeWidget w;
  w.kind = kind;
  w.id = get_str_field({"id"});
  w.style = style;

  switch (kind) {
    case WidgetKind::BUTTON: {
      w.text = get_str_field({"text", "label"});
      if (w.id.empty()) w.id = w.text;
      if (w.text.empty()) w.text = w.id;
      auto cb_ref = get_func_ref({"onClick", "on_click"});
      if (cb_ref) {
        w.on_click = [cb_ref](const std::string &id, const std::string &arg) {
          cb_ref->Invoke(id, arg);
        };
      }
      break;
    }

    case WidgetKind::TEXT: {
      w.text = get_str_field({"text", "label", "content"});
      break;
    }

    case WidgetKind::MARKDOWN: {
      w.text = get_str_field({"text", "content", "source"});
      break;
    }

    case WidgetKind::TEXT_INPUT: {
      w.placeholder = get_str_field({"placeholder"});
      w.value = get_str_field({"value", "val", "text"});
      auto cb_ref = get_func_ref({"onChange", "on_change"});
      if (cb_ref) {
        w.on_change = [cb_ref](const std::string &id, const std::string &arg) {
          cb_ref->Invoke(id, arg);
        };
      }
      break;
    }

    case WidgetKind::GAP: {
      float gw = (float)get_num_field({"width", "w"}, 0.0);
      float gh = (float)get_num_field({"height", "h"}, 0.0);
      w.style.width = Dimension::Px(gw);
      w.style.height = Dimension::Px(gh);
      break;
    }

    case WidgetKind::SPACER: {
      float flex = (float)get_num_field({"flex"}, 1.0);
      w.style.width = Dimension::Percent(flex);
      w.style.height = Dimension::Percent(flex);
      break;
    }

    case WidgetKind::ICON: {
      w.icon = get_str_field({"name", "icon"});
      break;
    }

    case WidgetKind::MODAL: {
      if (w.id.empty()) w.id = "modal";
      if (w.style.background_color == 0) w.style.background_color = 0x2a2e42FF;
      if (w.style.border_color == 0) w.style.border_color = 0x3b4261FF;
      if (w.style.padding_x == 0.0f) w.style.padding_x = 16.0f;
      if (w.style.padding_y == 0.0f) w.style.padding_y = 16.0f;
      break;
    }

    default:
      break;
  }

  // Children handling
  if (kind == WidgetKind::MODAL) {
    std::string title = get_str_field({"title"});
    if (!title.empty()) {
      w.children.push_back(DeclarativeWidget::Text(title, 0xFFFFFFFF, "font.ui"));
      w.children.push_back(DeclarativeWidget::Gap(0.0f, 12.0f));
    }
  }

  lua_getfield(L, abs_idx, "children");
  if (lua_istable(L, -1)) {
    int children_idx = lua_absindex(L, -1);
    size_t len = lua_rawlen(L, children_idx);
    for (size_t i = 1; i <= len; ++i) {
      lua_rawgeti(L, children_idx, (lua_Integer)i);
      DeclarativeWidget child = ParseLuaWidget(L, -1, runner, depth + 1);
      lua_pop(L, 1);
      w.children.push_back(std::move(child));
    }
    lua_pop(L, 1);
  } else {
    lua_pop(L, 1);
    size_t len = lua_rawlen(L, abs_idx);
    for (size_t i = 1; i <= len; ++i) {
      lua_rawgeti(L, abs_idx, (lua_Integer)i);
      DeclarativeWidget child = ParseLuaWidget(L, -1, runner, depth + 1);
      lua_pop(L, 1);
      w.children.push_back(std::move(child));
    }
  }

  return w;
}

// Declarative table helper constructors
static int Lua_UiText(lua_State *L)
{
  if (lua_isstring(L, 1)) {
    const char *s = lua_tostring(L, 1);
    lua_newtable(L);
    lua_pushstring(L, "text");
    lua_setfield(L, -2, "kind");
    lua_pushstring(L, s ? s : "");
    lua_setfield(L, -2, "text");
    return 1;
  }
  if (lua_istable(L, 1)) {
    lua_pushstring(L, "text");
    lua_setfield(L, 1, "kind");
    lua_pushvalue(L, 1);
    return 1;
  }
  lua_newtable(L);
  lua_pushstring(L, "text");
  lua_setfield(L, -2, "kind");
  lua_pushstring(L, "");
  lua_setfield(L, -2, "text");
  return 1;
}

static int Lua_UiButton(lua_State *L)
{
  if (lua_istable(L, 1)) {
    lua_pushstring(L, "button");
    lua_setfield(L, 1, "kind");
    lua_pushvalue(L, 1);
    return 1;
  }
  int top = lua_gettop(L);
  const char *arg1 = luaL_optstring(L, 1, "");
  const char *id = arg1;
  const char *label = arg1;
  int fn_idx = -1;

  if (top >= 2) {
    if (lua_isfunction(L, 2)) {
      fn_idx = 2;
    } else if (lua_isstring(L, 2)) {
      label = lua_tostring(L, 2);
      if (top >= 3 && lua_isfunction(L, 3)) {
        fn_idx = 3;
      }
    }
  }

  lua_newtable(L);
  lua_pushstring(L, "button");
  lua_setfield(L, -2, "kind");
  lua_pushstring(L, id);
  lua_setfield(L, -2, "id");
  lua_pushstring(L, label);
  lua_setfield(L, -2, "label");
  if (fn_idx > 0) {
    lua_pushvalue(L, fn_idx);
    lua_setfield(L, -2, "onClick");
  }
  return 1;
}

static int Lua_UiRow(lua_State *L)
{
  if (lua_istable(L, 1)) {
    lua_getfield(L, 1, "children");
    bool has_children = lua_istable(L, -1);
    lua_pop(L, 1);

    if (has_children) {
      lua_pushstring(L, "row");
      lua_setfield(L, 1, "kind");
      lua_pushvalue(L, 1);
      return 1;
    }

    lua_newtable(L);
    lua_pushstring(L, "row");
    lua_setfield(L, -2, "kind");
    lua_pushvalue(L, 1);
    lua_setfield(L, -2, "children");
    return 1;
  }
  lua_newtable(L);
  lua_pushstring(L, "row");
  lua_setfield(L, -2, "kind");
  lua_newtable(L);
  lua_setfield(L, -2, "children");
  return 1;
}

static int Lua_UiColumn(lua_State *L)
{
  if (lua_istable(L, 1)) {
    lua_getfield(L, 1, "children");
    bool has_children = lua_istable(L, -1);
    lua_pop(L, 1);

    if (has_children) {
      lua_pushstring(L, "column");
      lua_setfield(L, 1, "kind");
      lua_pushvalue(L, 1);
      return 1;
    }

    lua_newtable(L);
    lua_pushstring(L, "column");
    lua_setfield(L, -2, "kind");
    lua_pushvalue(L, 1);
    lua_setfield(L, -2, "children");
    return 1;
  }
  lua_newtable(L);
  lua_pushstring(L, "column");
  lua_setfield(L, -2, "kind");
  lua_newtable(L);
  lua_setfield(L, -2, "children");
  return 1;
}

// ui.markdown(source): markdown drawn as text, wrapped to the panel's width.
static int Lua_UiMarkdown(lua_State *L)
{
  const char *source = luaL_optstring(L, 1, "");
  lua_newtable(L);
  lua_pushstring(L, "markdown");
  lua_setfield(L, -2, "kind");
  lua_pushstring(L, source);
  lua_setfield(L, -2, "text");
  return 1;
}

static int Lua_UiTextInput(lua_State *L)
{
  if (lua_istable(L, 1)) {
    lua_pushstring(L, "textInput");
    lua_setfield(L, 1, "kind");
    lua_pushvalue(L, 1);
    return 1;
  }
  const char *id = luaL_optstring(L, 1, "");
  const char *ph = luaL_optstring(L, 2, "");
  const char *val = luaL_optstring(L, 3, "");

  lua_newtable(L);
  lua_pushstring(L, "textInput");
  lua_setfield(L, -2, "kind");
  lua_pushstring(L, id);
  lua_setfield(L, -2, "id");
  lua_pushstring(L, ph);
  lua_setfield(L, -2, "placeholder");
  lua_pushstring(L, val);
  lua_setfield(L, -2, "value");

  if (lua_gettop(L) >= 4 && lua_isfunction(L, 4)) {
    lua_pushvalue(L, 4);
    lua_setfield(L, -2, "onChange");
  }
  return 1;
}

static int Lua_UiGap(lua_State *L)
{
  double w = luaL_optnumber(L, 1, 0.0);
  double h = luaL_optnumber(L, 2, 0.0);
  lua_newtable(L);
  lua_pushstring(L, "gap");
  lua_setfield(L, -2, "kind");
  lua_pushnumber(L, w);
  lua_setfield(L, -2, "width");
  lua_pushnumber(L, h);
  lua_setfield(L, -2, "height");
  return 1;
}

static int Lua_UiSpacer(lua_State *L)
{
  double flex = luaL_optnumber(L, 1, 1.0);
  lua_newtable(L);
  lua_pushstring(L, "spacer");
  lua_setfield(L, -2, "kind");
  lua_pushnumber(L, flex);
  lua_setfield(L, -2, "flex");
  return 1;
}

static int Lua_UiModal(lua_State *L)
{
  if (lua_istable(L, 1)) {
    lua_pushstring(L, "modal");
    lua_setfield(L, 1, "kind");
    lua_pushvalue(L, 1);
    return 1;
  }
  lua_newtable(L);
  lua_pushstring(L, "modal");
  lua_setfield(L, -2, "kind");
  return 1;
}

static int Lua_NewText(lua_State *L)
{
  const char *content = luaL_optstring(L, 1, "");
  DeclarativeWidget w = DeclarativeWidget::Text(content);
  lua_pushinteger(L, UmkaHostApi::PushWidget(std::move(w)));
  return 1;
}

static int Lua_NewButton(lua_State *L)
{
  const char *id = luaL_optstring(L, 1, "");
  const char *label = luaL_optstring(L, 2, "");
  DeclarativeWidget w = DeclarativeWidget::Button(id, label);
  lua_pushinteger(L, UmkaHostApi::PushWidget(std::move(w)));
  return 1;
}

static int Lua_NewTextInput(lua_State *L)
{
  const char *id = luaL_optstring(L, 1, "");
  const char *placeholder = luaL_optstring(L, 2, "");
  const char *value = luaL_optstring(L, 3, "");
  DeclarativeWidget w = DeclarativeWidget::TextInput(id, placeholder, value);
  lua_pushinteger(L, UmkaHostApi::PushWidget(std::move(w)));
  return 1;
}

static int Lua_NewGap(lua_State *L)
{
  double width = luaL_checknumber(L, 1);
  double height = luaL_checknumber(L, 2);
  DeclarativeWidget w = DeclarativeWidget::Gap((float)width, (float)height);
  lua_pushinteger(L, UmkaHostApi::PushWidget(std::move(w)));
  return 1;
}

static int Lua_NewSpacer(lua_State *L)
{
  DeclarativeWidget w = DeclarativeWidget::Spacer();
  lua_pushinteger(L, UmkaHostApi::PushWidget(std::move(w)));
  return 1;
}

static int Lua_NewRow(lua_State *L)
{
  DeclarativeWidget w = DeclarativeWidget::Row({});
  lua_pushinteger(L, UmkaHostApi::PushWidget(std::move(w)));
  return 1;
}

static int Lua_NewColumn(lua_State *L)
{
  DeclarativeWidget w = DeclarativeWidget::Column({});
  lua_pushinteger(L, UmkaHostApi::PushWidget(std::move(w)));
  return 1;
}

static int Lua_NewModal(lua_State *L)
{
  const char *id = luaL_optstring(L, 1, "modal");
  WidgetStyle style;
  style.background_color = 0x2a2e42FF;
  style.border_color = 0x3b4261FF;
  style.padding_x = 16.0f;
  style.padding_y = 16.0f;
  DeclarativeWidget w = DeclarativeWidget::Modal(id, {}, style);
  lua_pushinteger(L, UmkaHostApi::PushWidget(std::move(w)));
  return 1;
}

static int Lua_AddChild(lua_State *L)
{
  int parent = (int)luaL_checkinteger(L, 1);
  int child = (int)luaL_checkinteger(L, 2);
  if (UmkaHostApi::ValidHandle(parent) && UmkaHostApi::ValidHandle(child)) {
    DeclarativeWidget *p = UmkaHostApi::GetWidget(parent);
    DeclarativeWidget *c = UmkaHostApi::GetWidget(child);
    if (p && c) {
      p->children.push_back(*c);
    }
  }
  return 0;
}

static int Lua_ShowModal(lua_State *L)
{
  const char *on_result = luaL_optstring(L, 2, "");
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();

  if (lua_isinteger(L, 1)) {
    int handle = (int)lua_tointeger(L, 1);
    bool ok = win && g_call.show_modal_fn && UmkaHostApi::ValidHandle(handle);
    if (ok) {
      DeclarativeWidget *w = UmkaHostApi::GetWidget(handle);
      if (w) {
        g_call.show_modal_fn(win, *w, g_call.active_runner, on_result ? on_result : "");
      } else {
        ok = false;
      }
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
  }

  if (lua_istable(L, 1)) {
    RefCnt<LuaRunner> runner = GetCurrentRunner(L);
    DeclarativeWidget w = ParseLuaWidget(L, 1, runner);
    if (w.kind != WidgetKind::MODAL) {
      WidgetStyle style;
      style.background_color = 0x2a2e42FF;
      style.border_color = 0x3b4261FF;
      style.padding_x = 16.0f;
      style.padding_y = 16.0f;
      std::string modal_id = w.id.empty() ? "modal" : w.id;
      std::vector<DeclarativeWidget> children;
      children.push_back(std::move(w));
      w = DeclarativeWidget::Modal(modal_id, std::move(children), style);
    }
    bool ok = win && g_call.show_modal_fn;
    if (ok) {
      WeakRef<LuaRunner> runner_ref = g_call.active_runner.Lock() ? g_call.active_runner : (runner ? runner->self_ref : WeakRef<LuaRunner>{});
      g_call.show_modal_fn(win, std::move(w), runner_ref, on_result ? on_result : "");
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
  }

  lua_pushboolean(L, 0);
  return 1;
}

static int Lua_CloseModal(lua_State */*L*/)
{
  UmkaHostApi::CloseActiveModal();
  return 0;
}

static int Lua_GetZoom(lua_State *L)
{
  const char *target = luaL_optstring(L, 1, "global");
  double factor = UmkaHostApi::QueryZoom(target);
  lua_pushnumber(L, factor);
  return 1;
}

static int Lua_SetZoom(lua_State *L)
{
  const char *target = luaL_optstring(L, 1, "global");
  double factor = luaL_checknumber(L, 2);
  bool ok = UmkaHostApi::ApplyZoom(target, factor);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_ZoomIn(lua_State *L)
{
  const char *target = luaL_optstring(L, 1, "global");
  double factor = UmkaHostApi::QueryZoom(target);
  bool ok = UmkaHostApi::ApplyZoom(target, factor + 0.1);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_ZoomOut(lua_State *L)
{
  const char *target = luaL_optstring(L, 1, "global");
  double factor = UmkaHostApi::QueryZoom(target);
  bool ok = UmkaHostApi::ApplyZoom(target, factor - 0.1);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_ZoomReset(lua_State *L)
{
  const char *target = luaL_optstring(L, 1, "global");
  bool ok = UmkaHostApi::ApplyZoom(target, 1.0);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_UiGetText(lua_State *L)
{
  const char *id = luaL_checkstring(L, 1);
  std::string text = UmkaHostApi::GetDeclarativeInputText(id ? id : "");
  lua_pushstring(L, text.c_str());
  return 1;
}

static int Lua_UiSetText(lua_State *L)
{
  const char *id = luaL_checkstring(L, 1);
  const char *text = luaL_optstring(L, 2, "");
  bool ok = UmkaHostApi::SetDeclarativeInputText(id ? id : "", text ? text : "");
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static const luaL_Reg ui_funcs[] = {
  {"newText", Lua_NewText},
  {"newButton", Lua_NewButton},
  {"newTextInput", Lua_NewTextInput},
  {"getInputText", Lua_UiGetText},
  {"setInputText", Lua_UiSetText},
  {"getText", Lua_UiGetText},
  {"setText", Lua_UiSetText},
  {"newGap", Lua_NewGap},
  {"newSpacer", Lua_NewSpacer},
  {"newRow", Lua_NewRow},
  {"newColumn", Lua_NewColumn},
  {"newModal", Lua_NewModal},
  {"addChild", Lua_AddChild},
  {"showModal", Lua_ShowModal},
  {"closeModal", Lua_CloseModal},
  {"text", Lua_UiText},
  {"markdown", Lua_UiMarkdown},
  {"button", Lua_UiButton},
  {"row", Lua_UiRow},
  {"column", Lua_UiColumn},
  {"col", Lua_UiColumn},
  {"textInput", Lua_UiTextInput},
  {"input", Lua_UiTextInput},
  {"gap", Lua_UiGap},
  {"spacer", Lua_UiSpacer},
  {"modal", Lua_UiModal},
  {"getZoom", Lua_GetZoom},
  {"setZoom", Lua_SetZoom},
  {"zoomIn", Lua_ZoomIn},
  {"zoomOut", Lua_ZoomOut},
  {"zoomReset", Lua_ZoomReset},
  {nullptr, nullptr}
};

static int luaopen_ui(lua_State *L)
{
  luaL_newlib(L, ui_funcs);
  return 1;
}

bool RegisterUiModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.ui", luaopen_ui, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "ui", luaopen_ui, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== git module ====================

static int Lua_GitAvailable(lua_State *L)
{
  GitHost *git = UmkaHostApi::GetGitHost();
  lua_pushboolean(L, git && git->Available());
  return 1;
}

static int Lua_GitPermitted(lua_State *L)
{
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  lua_pushboolean(L, git && runner && git->Permitted(*runner));
  return 1;
}

static int Lua_GitGetStatus(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::STATUS;
  req.req_id = req_id;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitGetBranches(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::BRANCHES;
  req.req_id = req_id;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitGetCommits(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  int max_count = (int)luaL_optinteger(L, 2, 20);
  const char *ref = luaL_optstring(L, 3, "HEAD");
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::COMMITS;
  req.req_id = req_id;
  req.max_count = max_count;
  req.ref = ref;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitGetStashes(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::STASHES;
  req.req_id = req_id;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitGetDiff(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *path = luaL_checkstring(L, 2);
  bool staged = lua_toboolean(L, 3) != 0;
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::DIFF;
  req.req_id = req_id;
  req.path = path;
  req.staged = staged;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitStageFile(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *path = luaL_checkstring(L, 2);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::STAGE;
  req.req_id = req_id;
  req.path = path;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitUnstageFile(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *path = luaL_checkstring(L, 2);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::UNSTAGE;
  req.req_id = req_id;
  req.path = path;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitDiscardFile(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *path = luaL_checkstring(L, 2);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::DISCARD;
  req.req_id = req_id;
  req.path = path;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

// Synchronous: opens a repository file in the editor now (no answer to wait for).
static int Lua_GitOpenFile(lua_State *L)
{
  const char *rel = luaL_checkstring(L, 1);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  std::string path = (git && runner && win) ? git->RepoFilePath(*runner, win, rel ? rel : "") : "";
  if (!path.empty()) UmkaHostApi::RequestOpenFile(path);
  lua_pushboolean(L, path.empty() ? 0 : 1);
  return 1;
}

static int Lua_GitShowCommit(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *ref = luaL_checkstring(L, 2);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::SHOW_COMMIT;
  req.req_id = req_id;
  req.ref = ref;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitGetFileHistory(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *path = luaL_checkstring(L, 2);
  int max_count = (int)luaL_optinteger(L, 3, 20);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::FILE_HISTORY;
  req.req_id = req_id;
  req.path = path;
  req.max_count = max_count;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitShowCommitFile(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *hash = luaL_checkstring(L, 2);
  const char *path = luaL_checkstring(L, 3);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::SHOW_COMMIT_FILE;
  req.req_id = req_id;
  req.ref = hash;
  req.path = path;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

// Synchronous, like openFile, and jumps to the file's first change or conflict.
static int Lua_GitOpenConflict(lua_State *L)
{
  const char *rel = luaL_checkstring(L, 1);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  std::string path = (git && runner && win && git->open_conflict) ? git->RepoFilePath(*runner, win, rel) : "";
  if (!path.empty()) git->open_conflict(win, path);
  lua_pushboolean(L, path.empty() ? 0 : 1);
  return 1;
}

// Synchronous and cheap: called from a panel's render. "" when no real file is active.
static int Lua_GitActiveFile(lua_State *L)
{
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  std::string path = (git && runner && runner->HasPermission("git")) ? git->ActiveRepoFile(runner->plugin_name, win) : "";
  lua_pushlstring(L, path.data(), path.size());
  return 1;
}

static int Lua_GitStageAll(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::STAGE_ALL;
  req.req_id = req_id;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitCommit(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *msg = luaL_checkstring(L, 2);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::COMMIT;
  req.req_id = req_id;
  req.message = msg;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitSwitchBranch(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *branch = luaL_checkstring(L, 2);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::SWITCH_BRANCH;
  req.req_id = req_id;
  req.branch = branch;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitCreateBranch(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *branch = luaL_checkstring(L, 2);
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::CREATE_BRANCH;
  req.req_id = req_id;
  req.branch = branch;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitStash(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *msg = luaL_optstring(L, 2, "");
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::STASH;
  req.req_id = req_id;
  req.message = msg;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitStashPop(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *stash_ref = luaL_optstring(L, 2, "");
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::STASH_POP;
  req.req_id = req_id;
  req.ref = stash_ref;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitStashDrop(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *stash_ref = luaL_optstring(L, 2, "");
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::STASH_DROP;
  req.req_id = req_id;
  req.ref = stash_ref;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitFetch(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *rem = luaL_optstring(L, 2, "");
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::FETCH;
  req.req_id = req_id;
  req.remote = rem;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitPull(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *rem = luaL_optstring(L, 2, "");
  const char *branch = luaL_optstring(L, 3, "");
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::PULL;
  req.req_id = req_id;
  req.remote = rem;
  req.branch = branch;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GitPush(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  const char *rem = luaL_optstring(L, 2, "");
  const char *branch = luaL_optstring(L, 3, "");
  bool up = lua_toboolean(L, 4) != 0;
  GitHost *git = UmkaHostApi::GetGitHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GitRequest req;
  req.kind = GitRequest::Kind::PUSH;
  req.req_id = req_id;
  req.remote = rem;
  req.branch = branch;
  req.set_upstream = up;
  bool ok = git && runner && git->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

// Serialization parsers for Lua plugins
static int Lua_GitParseStatus(lua_State *L)
{
  const char *payload = luaL_optstring(L, 1, "");
  lua_newtable(L);

  lua_newtable(L);
  int files_idx = lua_gettop(L);

  std::string_view text(payload);
  size_t start = 0;
  int file_counter = 1;

  while (start < text.size()) {
    size_t end = text.find('\n', start);
    std::string_view line = (end == std::string_view::npos) ? text.substr(start) : text.substr(start, end - start);
    start = (end == std::string_view::npos) ? text.size() : end + 1;

    if (line.empty()) continue;

    std::vector<std::string_view> cols;
    size_t col_start = 0;
    while (col_start < line.size()) {
      size_t col_end = line.find('\t', col_start);
      if (col_end == std::string_view::npos) {
        cols.push_back(line.substr(col_start));
        break;
      }
      cols.push_back(line.substr(col_start, col_end - col_start));
      col_start = col_end + 1;
    }

    if (cols.empty()) continue;

    if (cols[0] == "branch" && cols.size() >= 5) {
      lua_pushlstring(L, cols[1].data(), cols[1].size());
      lua_setfield(L, -3, "branch");

      int ahead = 0, behind = 0;
      std::from_chars(cols[2].data(), cols[2].data() + cols[2].size(), ahead);
      std::from_chars(cols[3].data(), cols[3].data() + cols[3].size(), behind);

      lua_pushinteger(L, ahead);
      lua_setfield(L, -3, "ahead");

      lua_pushinteger(L, behind);
      lua_setfield(L, -3, "behind");

      lua_pushlstring(L, cols[4].data(), cols[4].size());
      lua_setfield(L, -3, "upstream");
    } else if (cols[0] == "file" && cols.size() >= 4) {
      lua_newtable(L);
      bool staged = (cols[1] == "1");
      lua_pushboolean(L, staged);
      lua_setfield(L, -2, "staged");

      lua_pushlstring(L, cols[2].data(), cols[2].size());
      lua_setfield(L, -2, "state");

      lua_pushlstring(L, cols[3].data(), cols[3].size());
      lua_setfield(L, -2, "path");

      lua_rawseti(L, files_idx, file_counter++);
    }
  }

  lua_pushvalue(L, files_idx);
  lua_setfield(L, -3, "files");
  lua_pop(L, 1);

  return 1;
}

static int Lua_GitParseBranches(lua_State *L)
{
  const char *payload = luaL_optstring(L, 1, "");
  lua_newtable(L);

  lua_newtable(L);
  int branches_idx = lua_gettop(L);

  std::string_view text(payload);
  size_t start = 0;
  int branch_counter = 1;

  while (start < text.size()) {
    size_t end = text.find('\n', start);
    std::string_view line = (end == std::string_view::npos) ? text.substr(start) : text.substr(start, end - start);
    start = (end == std::string_view::npos) ? text.size() : end + 1;

    if (line.empty()) continue;

    size_t tab = line.find('\t');
    if (tab == std::string_view::npos) continue;

    std::string_view key = line.substr(0, tab);
    std::string_view val = line.substr(tab + 1);

    if (key == "current") {
      lua_pushlstring(L, val.data(), val.size());
      lua_setfield(L, -3, "current");
    } else if (key == "branch") {
      lua_pushlstring(L, val.data(), val.size());
      lua_rawseti(L, branches_idx, branch_counter++);
    }
  }

  lua_pushvalue(L, branches_idx);
  lua_setfield(L, -3, "branches");
  lua_pop(L, 1);

  return 1;
}

static int Lua_GitParseCommits(lua_State *L)
{
  const char *payload = luaL_optstring(L, 1, "");
  lua_newtable(L);
  int arr_idx = lua_gettop(L);

  std::string_view text(payload);
  size_t start = 0;
  int count = 1;

  while (start < text.size()) {
    size_t end = text.find('\n', start);
    std::string_view line = (end == std::string_view::npos) ? text.substr(start) : text.substr(start, end - start);
    start = (end == std::string_view::npos) ? text.size() : end + 1;

    if (line.empty()) continue;

    std::vector<std::string_view> cols;
    size_t col_start = 0;
    while (col_start < line.size()) {
      size_t col_end = line.find('\t', col_start);
      if (col_end == std::string_view::npos) {
        cols.push_back(line.substr(col_start));
        break;
      }
      cols.push_back(line.substr(col_start, col_end - col_start));
      col_start = col_end + 1;
    }

    if (cols.size() >= 5) {
      lua_newtable(L);
      lua_pushlstring(L, cols[0].data(), cols[0].size());
      lua_setfield(L, -2, "hash");

      lua_pushlstring(L, cols[1].data(), cols[1].size());
      lua_setfield(L, -2, "short_hash");
      lua_pushlstring(L, cols[1].data(), cols[1].size());
      lua_setfield(L, -2, "shortHash");

      lua_pushlstring(L, cols[2].data(), cols[2].size());
      lua_setfield(L, -2, "author");

      lua_pushlstring(L, cols[3].data(), cols[3].size());
      lua_setfield(L, -2, "date");

      lua_pushlstring(L, cols[4].data(), cols[4].size());
      lua_setfield(L, -2, "summary");

      lua_rawseti(L, arr_idx, count++);
    }
  }

  return 1;
}

static int Lua_GitParseStashes(lua_State *L)
{
  const char *payload = luaL_optstring(L, 1, "");
  lua_newtable(L);
  int arr_idx = lua_gettop(L);

  std::string_view text(payload);
  size_t start = 0;
  int count = 1;

  while (start < text.size()) {
    size_t end = text.find('\n', start);
    std::string_view line = (end == std::string_view::npos) ? text.substr(start) : text.substr(start, end - start);
    start = (end == std::string_view::npos) ? text.size() : end + 1;

    if (line.empty()) continue;

    std::vector<std::string_view> cols;
    size_t col_start = 0;
    while (col_start < line.size()) {
      size_t col_end = line.find('\t', col_start);
      if (col_end == std::string_view::npos) {
        cols.push_back(line.substr(col_start));
        break;
      }
      cols.push_back(line.substr(col_start, col_end - col_start));
      col_start = col_end + 1;
    }

    if (cols.size() >= 3) {
      lua_newtable(L);
      lua_pushlstring(L, cols[0].data(), cols[0].size());
      lua_setfield(L, -2, "index");

      lua_pushlstring(L, cols[1].data(), cols[1].size());
      lua_setfield(L, -2, "date");

      lua_pushlstring(L, cols[2].data(), cols[2].size());
      lua_setfield(L, -2, "message");

      lua_rawseti(L, arr_idx, count++);
    }
  }

  return 1;
}

static const luaL_Reg git_funcs[] = {
  {"available", Lua_GitAvailable},
  {"permitted", Lua_GitPermitted},
  {"getStatus", Lua_GitGetStatus},
  {"getBranches", Lua_GitGetBranches},
  {"getCommits", Lua_GitGetCommits},
  {"getStashes", Lua_GitGetStashes},
  {"getDiff", Lua_GitGetDiff},
  {"stageFile", Lua_GitStageFile},
  {"unstageFile", Lua_GitUnstageFile},
  {"discardFile", Lua_GitDiscardFile},
  {"showCommit", Lua_GitShowCommit},
  {"getFileHistory", Lua_GitGetFileHistory},
  {"showCommitFile", Lua_GitShowCommitFile},
  {"openFile", Lua_GitOpenFile},
  {"openConflict", Lua_GitOpenConflict},
  {"activeFile", Lua_GitActiveFile},
  {"stageAll", Lua_GitStageAll},
  {"commit", Lua_GitCommit},
  {"switchBranch", Lua_GitSwitchBranch},
  {"createBranch", Lua_GitCreateBranch},
  {"stash", Lua_GitStash},
  {"stashPop", Lua_GitStashPop},
  {"stashDrop", Lua_GitStashDrop},
  {"fetch", Lua_GitFetch},
  {"pull", Lua_GitPull},
  {"push", Lua_GitPush},
  {"parseStatus", Lua_GitParseStatus},
  {"parseBranches", Lua_GitParseBranches},
  {"parseCommits", Lua_GitParseCommits},
  {"parseStashes", Lua_GitParseStashes},
  {nullptr, nullptr}
};

static int luaopen_git(lua_State *L)
{
  luaL_newlib(L, git_funcs);
  return 1;
}

// ==================== panel module ====================

static int Lua_PanelSetRoot(lua_State *L)
{
  if (lua_isinteger(L, 1)) {
    int handle = (int)lua_tointeger(L, 1);
    lua_pushboolean(L, UmkaHostApi::SetPanelRoot(handle) ? 1 : 0);
    return 1;
  }
  if (lua_istable(L, 1)) {
    RefCnt<LuaRunner> runner = GetCurrentRunner(L);
    DeclarativeWidget root = ParseLuaWidget(L, 1, runner);
    lua_pushboolean(L, UmkaHostApi::SetPanelRootWidget(std::move(root)) ? 1 : 0);
    return 1;
  }
  lua_pushboolean(L, 0);
  return 1;
}

static const luaL_Reg panel_funcs[] = {
  {"setRoot", Lua_PanelSetRoot},
  {nullptr, nullptr}
};

static int luaopen_panel(lua_State *L)
{
  luaL_newlib(L, panel_funcs);
  return 1;
}

bool RegisterPanelModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.panel", luaopen_panel, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "panel", luaopen_panel, 1);
  lua_pop(runner.L, 1);
  return true;
}

bool RegisterGitModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.git", luaopen_git, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "git", luaopen_git, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== github module ====================

static int Lua_GithubAvailable(lua_State *L)
{
  GithubHost *gh = UmkaHostApi::GetGithubHost();
  lua_pushboolean(L, gh && gh->Available());
  return 1;
}

static int Lua_GithubPermitted(lua_State *L)
{
  GithubHost *gh = UmkaHostApi::GetGithubHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  lua_pushboolean(L, gh && runner && gh->Permitted(*runner));
  return 1;
}

static int Lua_GithubListPulls(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  GithubHost *gh = UmkaHostApi::GetGithubHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GithubRequest req;
  req.kind = GithubRequest::LIST;
  req.req_id = req_id;
  bool ok = gh && runner && gh->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GithubListIssues(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  GithubHost *gh = UmkaHostApi::GetGithubHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GithubRequest req;
  req.kind = GithubRequest::ISSUES;
  req.req_id = req_id;
  bool ok = gh && runner && gh->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GithubPlanMerge(lua_State *L)
{
  int req_id = (int)luaL_checkinteger(L, 1);
  int upto = (int)luaL_checkinteger(L, 2);
  const char *method = luaL_optstring(L, 3, "");
  GithubHost *gh = UmkaHostApi::GetGithubHost();
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  GithubRequest req;
  req.kind = GithubRequest::PLAN;
  req.req_id = req_id;
  req.upto = upto;
  req.method = method ? method : "";
  bool ok = gh && runner && gh->Submit(runner, win, std::move(req));
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_GithubParsePulls(lua_State *L)
{
  const char *payload = luaL_optstring(L, 1, "");
  lua_newtable(L);

  lua_newtable(L);
  int pulls_idx = lua_gettop(L);

  std::string_view text(payload);
  size_t start = 0;
  int pull_counter = 1;

  while (start < text.size()) {
    size_t end = text.find('\n', start);
    std::string_view line = (end == std::string_view::npos) ? text.substr(start) : text.substr(start, end - start);
    start = (end == std::string_view::npos) ? text.size() : end + 1;

    if (line.empty()) continue;

    if (line.rfind("repo ", 0) == 0) {
      std::string_view repo = line.substr(5);
      lua_pushlstring(L, repo.data(), repo.size());
      lua_setfield(L, -3, "repo");
      continue;
    }

    std::vector<std::string_view> cols;
    size_t col_start = 0;
    while (col_start < line.size()) {
      size_t col_end = line.find('\t', col_start);
      if (col_end == std::string_view::npos) {
        cols.push_back(line.substr(col_start));
        break;
      }
      cols.push_back(line.substr(col_start, col_end - col_start));
      col_start = col_end + 1;
    }

    if (cols.size() >= 4) {
      lua_newtable(L);

      int num = 0;
      std::from_chars(cols[0].data(), cols[0].data() + cols[0].size(), num);
      lua_pushinteger(L, num);
      lua_setfield(L, -2, "number");

      lua_pushlstring(L, cols[1].data(), cols[1].size());
      lua_setfield(L, -2, "head");

      lua_pushlstring(L, cols[2].data(), cols[2].size());
      lua_setfield(L, -2, "base");

      bool draft = (cols[3] == "true");
      lua_pushboolean(L, draft);
      lua_setfield(L, -2, "draft");

      lua_rawseti(L, pulls_idx, pull_counter++);
    }
  }

  lua_pushvalue(L, pulls_idx);
  lua_setfield(L, -3, "pulls");
  lua_pop(L, 1);

  return 1;
}

static int Lua_GithubParseIssues(lua_State *L)
{
  const char *payload = luaL_optstring(L, 1, "");
  lua_newtable(L);

  lua_newtable(L);
  int issues_idx = lua_gettop(L);

  std::string_view text(payload);
  size_t start = 0;
  int issue_counter = 1;

  while (start < text.size()) {
    size_t end = text.find('\n', start);
    std::string_view line = (end == std::string_view::npos) ? text.substr(start) : text.substr(start, end - start);
    start = (end == std::string_view::npos) ? text.size() : end + 1;

    if (line.empty()) continue;

    if (line.rfind("repo ", 0) == 0) {
      std::string_view repo = line.substr(5);
      lua_pushlstring(L, repo.data(), repo.size());
      lua_setfield(L, -3, "repo");
      continue;
    }

    std::vector<std::string_view> cols;
    size_t col_start = 0;
    while (col_start < line.size()) {
      size_t col_end = line.find('\t', col_start);
      if (col_end == std::string_view::npos) {
        cols.push_back(line.substr(col_start));
        break;
      }
      cols.push_back(line.substr(col_start, col_end - col_start));
      col_start = col_end + 1;
    }

    if (cols.size() >= 6) {
      lua_newtable(L);

      int num = 0;
      std::from_chars(cols[0].data(), cols[0].data() + cols[0].size(), num);
      lua_pushinteger(L, num);
      lua_setfield(L, -2, "number");

      lua_pushlstring(L, cols[1].data(), cols[1].size());
      lua_setfield(L, -2, "title");

      lua_pushlstring(L, cols[2].data(), cols[2].size());
      lua_setfield(L, -2, "author");

      lua_newtable(L);
      std::string_view raw_labels = cols[3];
      int label_counter = 1;
      size_t l_start = 0;
      while (l_start < raw_labels.size()) {
        size_t l_end = raw_labels.find(',', l_start);
        std::string_view label = (l_end == std::string_view::npos) ? raw_labels.substr(l_start) : raw_labels.substr(l_start, l_end - l_start);
        if (!label.empty()) {
          lua_pushlstring(L, label.data(), label.size());
          lua_rawseti(L, -2, label_counter++);
        }
        if (l_end == std::string_view::npos) break;
        l_start = l_end + 1;
      }
      lua_setfield(L, -2, "labels");

      lua_pushlstring(L, cols[4].data(), cols[4].size());
      lua_setfield(L, -2, "url");

      int64_t updated_at = 0;
      std::from_chars(cols[5].data(), cols[5].data() + cols[5].size(), updated_at);
      lua_pushinteger(L, updated_at);
      lua_setfield(L, -2, "updatedAt");
      lua_pushinteger(L, updated_at);
      lua_setfield(L, -2, "updated_at");

      lua_rawseti(L, issues_idx, issue_counter++);
    }
  }

  lua_pushvalue(L, issues_idx);
  lua_setfield(L, -3, "issues");
  lua_pop(L, 1);

  return 1;
}

static int Lua_GithubParsePlan(lua_State *L)
{
  const char *payload = luaL_optstring(L, 1, "");
  lua_newtable(L);

  std::string_view text(payload);
  size_t start = 0;
  int step_counter = 1;

  while (start < text.size()) {
    size_t end = text.find('\n', start);
    std::string_view line = (end == std::string_view::npos) ? text.substr(start) : text.substr(start, end - start);
    start = (end == std::string_view::npos) ? text.size() : end + 1;

    if (!line.empty()) {
      lua_pushlstring(L, line.data(), line.size());
      lua_rawseti(L, -2, step_counter++);
    }
  }

  return 1;
}

static const luaL_Reg github_funcs[] = {
  {"available", Lua_GithubAvailable},
  {"permitted", Lua_GithubPermitted},
  {"listPulls", Lua_GithubListPulls},
  {"list_pulls", Lua_GithubListPulls},
  {"listIssues", Lua_GithubListIssues},
  {"list_issues", Lua_GithubListIssues},
  {"planMerge", Lua_GithubPlanMerge},
  {"plan_merge", Lua_GithubPlanMerge},
  {"parsePulls", Lua_GithubParsePulls},
  {"parse_pulls", Lua_GithubParsePulls},
  {"parseIssues", Lua_GithubParseIssues},
  {"parse_issues", Lua_GithubParseIssues},
  {"parsePlan", Lua_GithubParsePlan},
  {"parse_plan", Lua_GithubParsePlan},
  {nullptr, nullptr}
};

static int luaopen_github(lua_State *L)
{
  luaL_newlib(L, github_funcs);
  return 1;
}

bool RegisterGitHubModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.github", luaopen_github, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "github", luaopen_github, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== workspace module ====================

static int Lua_WorkspaceGetRoot(lua_State *L)
{
  std::string root = UmkaHostApi::GetWorkspaceRoot();
  lua_pushlstring(L, root.data(), root.size());
  return 1;
}

static int Lua_WorkspaceGetActiveFile(lua_State *L)
{
  std::string file = UmkaHostApi::GetWorkspaceActiveFile();
  lua_pushlstring(L, file.data(), file.size());
  return 1;
}

static int Lua_WorkspaceGetOpenFiles(lua_State *L)
{
  std::vector<std::string> files = UmkaHostApi::GetWorkspaceOpenFiles();
  lua_createtable(L, (int)files.size(), 0);
  for (size_t i = 0; i < files.size(); ++i) {
    lua_pushlstring(L, files[i].data(), files[i].size());
    lua_rawseti(L, -2, (lua_Integer)(i + 1));
  }
  return 1;
}

static int Lua_WorkspaceFindFiles(lua_State *L)
{
  const char *pattern = luaL_optstring(L, 1, "");
  std::vector<std::string> files = UmkaHostApi::FindWorkspaceFiles(pattern ? pattern : "");
  lua_createtable(L, (int)files.size(), 0);
  for (size_t i = 0; i < files.size(); ++i) {
    lua_pushlstring(L, files[i].data(), files[i].size());
    lua_rawseti(L, -2, (lua_Integer)(i + 1));
  }
  return 1;
}

static const luaL_Reg workspace_funcs[] = {
  {"getRoot", Lua_WorkspaceGetRoot},
  {"getActiveFile", Lua_WorkspaceGetActiveFile},
  {"getOpenFiles", Lua_WorkspaceGetOpenFiles},
  {"findFiles", Lua_WorkspaceFindFiles},
  {nullptr, nullptr}
};

static int luaopen_workspace(lua_State *L)
{
  luaL_newlib(L, workspace_funcs);
  return 1;
}

bool RegisterWorkspaceModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.workspace", luaopen_workspace, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "workspace", luaopen_workspace, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== window module ====================

static int Lua_WindowSetStatusBarItem(lua_State *L)
{
  const char *id = luaL_checkstring(L, 1);
  const char *text = luaL_checkstring(L, 2);
  const char *cmd = luaL_optstring(L, 3, "");
  bool ok = UmkaHostApi::SetStatusBarItem(id ? id : "", text ? text : "", cmd ? cmd : "");
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_WindowSetStatusBarButton(lua_State *L)
{
  const char *id = luaL_checkstring(L, 1);
  const char *text = luaL_checkstring(L, 2);
  const char *cmd = luaL_optstring(L, 3, "");
  bool ok = UmkaHostApi::SetStatusBarItem(id ? id : "", text ? text : "", cmd ? cmd : "");
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_WindowGetStatusBarItem(lua_State *L)
{
  const char *id = luaL_checkstring(L, 1);
  std::string text = UmkaHostApi::GetStatusBarItem(id ? id : "");
  lua_pushlstring(L, text.data(), text.size());
  return 1;
}

static int Lua_WindowRemoveStatusBarItem(lua_State *L)
{
  const char *id = luaL_checkstring(L, 1);
  bool ok = UmkaHostApi::RemoveStatusBarItem(id ? id : "");
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_WindowGetWidth(lua_State *L)
{
  lua_pushinteger(L, UmkaHostApi::GetWindowWidth());
  return 1;
}

static int Lua_WindowGetHeight(lua_State *L)
{
  lua_pushinteger(L, UmkaHostApi::GetWindowHeight());
  return 1;
}

static int Lua_WindowIsFocused(lua_State *L)
{
  lua_pushboolean(L, UmkaHostApi::IsWindowFocused() ? 1 : 0);
  return 1;
}

static int Lua_WindowShowActionPrompt(lua_State *L)
{
  const char *title = luaL_optstring(L, 1, "Action Required");
  const char *message = luaL_optstring(L, 2, "");

  std::vector<std::string> actions;
  if (lua_istable(L, 3)) {
    int n = (int)lua_rawlen(L, 3);
    for (int i = 1; i <= n; ++i) {
      lua_rawgeti(L, 3, i);
      const char *s = lua_tostring(L, -1);
      if (s) actions.push_back(s);
      lua_pop(L, 1);
    }
  }

  static uint64_t g_lua_action_prompt_cb_counter = 0;
  std::string on_result;
  if (lua_isfunction(L, 4)) {
    on_result = "_redactor_action_prompt_cb_" + std::to_string(++g_lua_action_prompt_cb_counter);
    lua_pushvalue(L, 4);
    lua_setglobal(L, on_result.c_str());
  } else if (lua_isstring(L, 4)) {
    on_result = lua_tostring(L, 4);
  }

  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  if (!win || !g_call.show_modal_fn) {
    lua_pushboolean(L, 0);
    return 1;
  }

  DeclarativeWidget prompt = DeclarativeWidget::Modal(title ? title : "Action Required");
  prompt.style.background_color = 0x2a2e42FF;
  prompt.style.border_color = 0x3b4261FF;
  prompt.style.padding_x = 16.0f;
  prompt.style.padding_y = 16.0f;

  if (message && *message) {
    prompt.children.push_back(DeclarativeWidget::Text(message));
    prompt.children.push_back(DeclarativeWidget::Gap(0, 12));
  }

  std::vector<DeclarativeWidget> row_children;
  for (const auto &act : actions) {
    row_children.push_back(DeclarativeWidget::Button(act, act));
    row_children.push_back(DeclarativeWidget::Gap(8, 0));
  }
  if (!row_children.empty()) {
    row_children.pop_back();
  }
  prompt.children.push_back(DeclarativeWidget::Row(std::move(row_children)));

  WeakRef<LuaRunner> runner_ref = g_call.active_runner;
  if (!runner_ref.Lock()) {
    RefCnt<LuaRunner> cur = GetCurrentRunner(L);
    if (cur) runner_ref = cur->self_ref;
  }

  g_call.show_modal_fn(win, std::move(prompt), runner_ref, on_result);
  lua_pushboolean(L, 1);
  return 1;
}

static int Lua_WindowShowQuickPick(lua_State *L)
{
  std::vector<UmkaHostApi::QuickPickItem> items;
  if (lua_istable(L, 1)) {
    int n = (int)lua_rawlen(L, 1);
    for (int i = 1; i <= n; ++i) {
      lua_rawgeti(L, 1, i);
      if (lua_isstring(L, -1)) {
        const char *s = lua_tostring(L, -1);
        if (s) items.push_back({s, s, ""});
      } else if (lua_istable(L, -1)) {
        std::string id, label, desc;
        lua_getfield(L, -1, "id");
        if (lua_isstring(L, -1)) id = lua_tostring(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "label");
        if (lua_isstring(L, -1)) label = lua_tostring(L, -1);
        lua_pop(L, 1);

        lua_getfield(L, -1, "description");
        if (lua_isstring(L, -1)) desc = lua_tostring(L, -1);
        lua_pop(L, 1);

        if (id.empty() && !label.empty()) id = label;
        if (label.empty() && !id.empty()) label = id;

        items.push_back({std::move(id), std::move(label), std::move(desc)});
      }
      lua_pop(L, 1);
    }
  }

  std::string placeholder = "Select an item...";
  int cb_idx = 2;
  if (lua_isstring(L, 2) && (lua_isfunction(L, 3) || lua_isstring(L, 3))) {
    placeholder = lua_tostring(L, 2);
    cb_idx = 3;
  } else if (lua_istable(L, 2) && (lua_isfunction(L, 3) || lua_isstring(L, 3))) {
    lua_getfield(L, 2, "placeholder");
    if (lua_isstring(L, -1)) placeholder = lua_tostring(L, -1);
    lua_pop(L, 1);
    cb_idx = 3;
  }

  static uint64_t g_lua_quick_pick_cb_counter = 0;
  std::string on_result;
  if (lua_isfunction(L, cb_idx)) {
    on_result = "_redactor_quick_pick_cb_" + std::to_string(++g_lua_quick_pick_cb_counter);
    lua_pushvalue(L, cb_idx);
    lua_setglobal(L, on_result.c_str());
  } else if (lua_isstring(L, cb_idx)) {
    on_result = lua_tostring(L, cb_idx);
  }

  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  if (!win || !g_call.show_quick_pick_fn) {
    lua_pushboolean(L, 0);
    return 1;
  }

  WeakRef<LuaRunner> runner_ref = g_call.active_runner;
  if (!runner_ref.Lock()) {
    RefCnt<LuaRunner> cur = GetCurrentRunner(L);
    if (cur) runner_ref = cur->self_ref;
  }

  g_call.show_quick_pick_fn(win, std::move(items), placeholder, runner_ref, on_result);
  lua_pushboolean(L, 1);
  return 1;
}

static const luaL_Reg window_funcs[] = {
  {"setStatusBarItem", Lua_WindowSetStatusBarItem},
  {"setStatusBarButton", Lua_WindowSetStatusBarButton},
  {"getStatusBarItem", Lua_WindowGetStatusBarItem},
  {"removeStatusBarItem", Lua_WindowRemoveStatusBarItem},
  {"getWidth", Lua_WindowGetWidth},
  {"getHeight", Lua_WindowGetHeight},
  {"isFocused", Lua_WindowIsFocused},
  {"showActionPrompt", Lua_WindowShowActionPrompt},
  {"showQuickPick", Lua_WindowShowQuickPick},
  {nullptr, nullptr}
};

static int luaopen_window(lua_State *L)
{
  luaL_newlib(L, window_funcs);
  return 1;
}

bool RegisterWindowModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.window", luaopen_window, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "window", luaopen_window, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== diagnostics module ====================

static int Lua_DiagnosticsSet(lua_State *L)
{
  const char *file_path = luaL_optstring(L, 1, "");
  std::string collection_id = "default";
  int table_idx = 2;

  if (lua_istable(L, 2) && (lua_isnoneornil(L, 3))) {
    table_idx = 2;
  } else {
    if (lua_isstring(L, 2)) {
      collection_id = lua_tostring(L, 2);
    }
    table_idx = 3;
  }

  std::vector<LspDiagnostic> diags;
  if (lua_istable(L, table_idx)) {
    lua_Integer n = luaL_len(L, table_idx);
    for (lua_Integer i = 1; i <= n; ++i) {
      lua_rawgeti(L, table_idx, i);
      if (lua_istable(L, -1)) {
        LspDiagnostic d;

        // startLine / start_line / line
        lua_getfield(L, -1, "startLine");
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          lua_getfield(L, -1, "start_line");
          if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            lua_getfield(L, -1, "line");
          }
        }
        lua_Integer sl = lua_tointeger(L, -1);
        lua_pop(L, 1);
        d.line_start = (UZ)(sl >= 0 ? sl : 0);

        // startCol / start_col / col / column
        lua_getfield(L, -1, "startCol");
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          lua_getfield(L, -1, "start_col");
          if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            lua_getfield(L, -1, "col");
            if (lua_isnil(L, -1)) {
              lua_pop(L, 1);
              lua_getfield(L, -1, "column");
            }
          }
        }
        lua_Integer sc = lua_tointeger(L, -1);
        lua_pop(L, 1);
        d.col_start = (UZ)(sc >= 0 ? sc : 0);

        // endLine / end_line
        lua_getfield(L, -1, "endLine");
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          lua_getfield(L, -1, "end_line");
        }
        if (!lua_isnil(L, -1)) {
          lua_Integer el = lua_tointeger(L, -1);
          d.line_end = (UZ)(el >= 0 ? el : d.line_start);
        } else {
          d.line_end = d.line_start;
        }
        lua_pop(L, 1);

        // endCol / end_col
        lua_getfield(L, -1, "endCol");
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          lua_getfield(L, -1, "end_col");
        }
        if (!lua_isnil(L, -1)) {
          lua_Integer ec = lua_tointeger(L, -1);
          d.col_end = (UZ)(ec >= 0 ? ec : d.col_start);
        } else {
          d.col_end = d.col_start;
        }
        lua_pop(L, 1);

        // message / msg
        lua_getfield(L, -1, "message");
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          lua_getfield(L, -1, "msg");
        }
        if (const char *msg = lua_tostring(L, -1)) {
          d.msg = msg;
        }
        lua_pop(L, 1);

        // severity: number or string ("error", "warning", "warn", "info", "hint")
        lua_getfield(L, -1, "severity");
        if (lua_isnumber(L, -1)) {
          d.severity = (int)lua_tointeger(L, -1);
        } else if (lua_isstring(L, -1)) {
          std::string sev_str = lua_tostring(L, -1);
          std::transform(sev_str.begin(), sev_str.end(), sev_str.begin(), ::tolower);
          if (sev_str == "error" || sev_str == "err") d.severity = 1;
          else if (sev_str == "warning" || sev_str == "warn") d.severity = 2;
          else if (sev_str == "info" || sev_str == "information") d.severity = 3;
          else if (sev_str == "hint") d.severity = 4;
          else d.severity = 1;
        } else {
          d.severity = 1;
        }
        if (d.severity < 1 || d.severity > 4) d.severity = 1;
        lua_pop(L, 1);

        // source
        lua_getfield(L, -1, "source");
        if (const char *src = lua_tostring(L, -1)) {
          d.source = src;
        }
        lua_pop(L, 1);

        // code
        lua_getfield(L, -1, "code");
        if (!lua_isnil(L, -1)) {
          if (const char *code_str = lua_tostring(L, -1)) {
            d.code = code_str;
          }
        }
        lua_pop(L, 1);

        diags.push_back(std::move(d));
      }
      lua_pop(L, 1);
    }
  }

  bool ok = UmkaHostApi::SetDiagnostics(file_path, collection_id, diags);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_DiagnosticsClear(lua_State *L)
{
  if (lua_isnoneornil(L, 1)) {
    bool ok = UmkaHostApi::ClearAllDiagnostics();
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
  }
  const char *file_path = luaL_optstring(L, 1, "");
  const char *collection_id = luaL_optstring(L, 2, "");
  bool ok = UmkaHostApi::ClearDiagnostics(file_path, collection_id);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_DiagnosticsClearAll(lua_State *L)
{
  bool ok = UmkaHostApi::ClearAllDiagnostics();
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_DiagnosticsGet(lua_State *L)
{
  const char *file_path = luaL_optstring(L, 1, "");
  const char *collection_id = luaL_optstring(L, 2, "");
  std::vector<LspDiagnostic> diags = UmkaHostApi::GetDiagnostics(file_path, collection_id);

  lua_createtable(L, (int)diags.size(), 0);
  for (size_t i = 0; i < diags.size(); ++i) {
    const auto &d = diags[i];
    lua_createtable(L, 0, 8);
    lua_pushinteger(L, (lua_Integer)d.line_start);
    lua_setfield(L, -2, "startLine");
    lua_pushinteger(L, (lua_Integer)d.col_start);
    lua_setfield(L, -2, "startCol");
    lua_pushinteger(L, (lua_Integer)d.line_end);
    lua_setfield(L, -2, "endLine");
    lua_pushinteger(L, (lua_Integer)d.col_end);
    lua_setfield(L, -2, "endCol");
    lua_pushstring(L, d.msg.c_str());
    lua_setfield(L, -2, "message");
    lua_pushinteger(L, d.severity);
    lua_setfield(L, -2, "severity");
    lua_pushstring(L, d.source.c_str());
    lua_setfield(L, -2, "source");
    lua_pushstring(L, d.code.c_str());
    lua_setfield(L, -2, "code");

    lua_rawseti(L, -2, (lua_Integer)(i + 1));
  }
  return 1;
}

static const luaL_Reg diagnostics_funcs[] = {
  {"set", Lua_DiagnosticsSet},
  {"clear", Lua_DiagnosticsClear},
  {"clearAll", Lua_DiagnosticsClearAll},
  {"get", Lua_DiagnosticsGet},
  {nullptr, nullptr}
};

static int luaopen_diagnostics(lua_State *L)
{
  luaL_newlib(L, diagnostics_funcs);

  // Constants
  lua_createtable(L, 0, 4);
  lua_pushinteger(L, 1);
  lua_setfield(L, -2, "ERROR");
  lua_pushinteger(L, 2);
  lua_setfield(L, -2, "WARNING");
  lua_pushinteger(L, 3);
  lua_setfield(L, -2, "INFO");
  lua_pushinteger(L, 4);
  lua_setfield(L, -2, "HINT");
  lua_setfield(L, -2, "Severity");

  lua_pushinteger(L, 1);
  lua_setfield(L, -2, "ERROR");
  lua_pushinteger(L, 2);
  lua_setfield(L, -2, "WARNING");
  lua_pushinteger(L, 3);
  lua_setfield(L, -2, "INFO");
  lua_pushinteger(L, 4);
  lua_setfield(L, -2, "HINT");

  return 1;
}

bool RegisterDiagnosticsModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.diagnostics", luaopen_diagnostics, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "diagnostics", luaopen_diagnostics, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== storage module ====================

static int Lua_StorageReadText(lua_State *L)
{
  const char *key = luaL_checkstring(L, 1);
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  bool has_perm = runner && runner->HasPermission("storage");
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  if (!UmkaHostApi::StorageHasKey(plugin_name, has_perm, key ? key : "", win)) {
    if (lua_gettop(L) >= 2) {
      lua_pushvalue(L, 2);
      return 1;
    }
    lua_pushnil(L);
    return 1;
  }
  std::string text = UmkaHostApi::StorageReadText(plugin_name, has_perm, key ? key : "", win);
  lua_pushlstring(L, text.data(), text.size());
  return 1;
}

static int Lua_StorageWriteText(lua_State *L)
{
  const char *key = luaL_checkstring(L, 1);
  const char *text = luaL_checkstring(L, 2);
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  bool has_perm = runner && runner->HasPermission("storage");
  bool ok = UmkaHostApi::StorageWriteText(plugin_name, has_perm, key ? key : "", text ? text : "", UmkaHostApi::GetActiveWindow());
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_StorageDeleteKey(lua_State *L)
{
  const char *key = luaL_checkstring(L, 1);
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  bool has_perm = runner && runner->HasPermission("storage");
  bool ok = UmkaHostApi::StorageDeleteKey(plugin_name, has_perm, key ? key : "", UmkaHostApi::GetActiveWindow());
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_StorageHasKey(lua_State *L)
{
  const char *key = luaL_checkstring(L, 1);
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  bool has_perm = runner && runner->HasPermission("storage");
  bool ok = UmkaHostApi::StorageHasKey(plugin_name, has_perm, key ? key : "", UmkaHostApi::GetActiveWindow());
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_StorageListKeys(lua_State *L)
{
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  bool has_perm = runner && runner->HasPermission("storage");
  std::vector<std::string> keys = UmkaHostApi::StorageListKeys(plugin_name, has_perm, UmkaHostApi::GetActiveWindow());
  lua_createtable(L, (int)keys.size(), 0);
  for (size_t i = 0; i < keys.size(); ++i) {
    lua_pushlstring(L, keys[i].data(), keys[i].size());
    lua_rawseti(L, -2, (lua_Integer)(i + 1));
  }
  return 1;
}

static const luaL_Reg storage_funcs[] = {
  {"readText", Lua_StorageReadText},
  {"read_text", Lua_StorageReadText},
  {"get", Lua_StorageReadText},
  {"writeText", Lua_StorageWriteText},
  {"write_text", Lua_StorageWriteText},
  {"set", Lua_StorageWriteText},
  {"deleteKey", Lua_StorageDeleteKey},
  {"delete_key", Lua_StorageDeleteKey},
  {"delete", Lua_StorageDeleteKey},
  {"remove", Lua_StorageDeleteKey},
  {"hasKey", Lua_StorageHasKey},
  {"has_key", Lua_StorageHasKey},
  {"has", Lua_StorageHasKey},
  {"listKeys", Lua_StorageListKeys},
  {"list_keys", Lua_StorageListKeys},
  {"list", Lua_StorageListKeys},
  {nullptr, nullptr}
};

static int luaopen_storage(lua_State *L)
{
  luaL_newlib(L, storage_funcs);
  return 1;
}

bool RegisterStorageModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.storage", luaopen_storage, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "storage", luaopen_storage, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== config module ====================

static int Lua_ConfigGet(lua_State *L)
{
  const char *key = luaL_checkstring(L, 1);
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();

  bool has_key = UmkaHostApi::ConfigHas(plugin_name, key ? key : "", win);
  if (!has_key) {
    if (lua_gettop(L) >= 2) {
      lua_pushvalue(L, 2);
      return 1;
    }
    lua_pushnil(L);
    return 1;
  }

  std::string val = UmkaHostApi::ConfigGet(plugin_name, key ? key : "", "", win);
  std::string type = UmkaHostApi::GetManifestConfigType(plugin_name, key ? key : "");

  // If caller provided a boolean default or manifest declared type is boolean:
  if ((lua_gettop(L) >= 2 && lua_isboolean(L, 2)) || type == "boolean") {
    lua_pushboolean(L, val == "true" || val == "1");
    return 1;
  }
  // If caller provided an integer default or manifest declared type is integer:
  if ((lua_gettop(L) >= 2 && lua_isinteger(L, 2)) || type == "integer") {
    try {
      lua_pushinteger(L, std::stoll(val));
      return 1;
    } catch (...) {}
  }
  // If caller provided a number default or manifest declared type is number:
  if ((lua_gettop(L) >= 2 && lua_isnumber(L, 2)) || type == "number") {
    try {
      lua_pushnumber(L, std::stod(val));
      return 1;
    } catch (...) {}
  }

  lua_pushlstring(L, val.data(), val.size());
  return 1;
}

static int Lua_ConfigSet(lua_State *L)
{
  const char *key = luaL_checkstring(L, 1);
  std::string val_str;
  if (lua_isboolean(L, 2)) {
    val_str = lua_toboolean(L, 2) ? "true" : "false";
  } else if (lua_isinteger(L, 2)) {
    val_str = std::to_string(lua_tointeger(L, 2));
  } else if (lua_isnumber(L, 2)) {
    val_str = std::to_string(lua_tonumber(L, 2));
  } else if (lua_isstring(L, 2)) {
    val_str = lua_tostring(L, 2);
  } else {
    luaL_error(L, "config.set: value must be a string, boolean, or number");
    return 0;
  }

  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  bool ok = UmkaHostApi::ConfigSet(plugin_name, key ? key : "", val_str, UmkaHostApi::GetActiveWindow());
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_ConfigHas(lua_State *L)
{
  const char *key = luaL_checkstring(L, 1);
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  bool ok = UmkaHostApi::ConfigHas(plugin_name, key ? key : "", UmkaHostApi::GetActiveWindow());
  lua_pushboolean(L, ok);
  return 1;
}

static const luaL_Reg config_funcs[] = {
  {"get", Lua_ConfigGet},
  {"set", Lua_ConfigSet},
  {"has", Lua_ConfigHas},
  {"has_key", Lua_ConfigHas},
  {"hasKey", Lua_ConfigHas},
  {nullptr, nullptr}
};

static int luaopen_config(lua_State *L)
{
  luaL_newlib(L, config_funcs);
  return 1;
}

bool RegisterConfigModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.config", luaopen_config, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "config", luaopen_config, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== tasks module ====================

static int Lua_TasksPermitted(lua_State *L)
{
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  TaskHost *host = UmkaHostApi::GetTaskHost();
  bool ok = runner && host && host->Permitted(*runner);
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_TasksSpawn(lua_State *L)
{
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  TaskHost *host = UmkaHostApi::GetTaskHost();
  if (!runner || !host || !host->Permitted(*runner)) {
    lua_pushnil(L);
    return 1;
  }

  ScriptTaskSpec spec;
  const char *cmd = luaL_checkstring(L, 1);
  spec.command = cmd ? cmd : "";

  if (lua_istable(L, 2)) {
    int len = (int)lua_rawlen(L, 2);
    for (int i = 1; i <= len; ++i) {
      lua_rawgeti(L, 2, i);
      if (const char *s = lua_tostring(L, -1)) {
        spec.args.push_back(s);
      }
      lua_pop(L, 1);
    }
  }

  if (lua_isstring(L, 3)) {
    spec.cwd = lua_tostring(L, 3);
  }

  int task_id = host->Submit(runner, UmkaHostApi::GetActiveWindow(), MakeScriptTaskRequest(std::move(spec)));
  if (task_id > 0) {
    lua_pushinteger(L, task_id);
  } else {
    lua_pushnil(L);
  }
  return 1;
}

static int Lua_TasksExecute(lua_State *L)
{
  RefCnt<LuaRunner> runner = GetActiveRunner().Lock();
  TaskHost *host = UmkaHostApi::GetTaskHost();
  if (!runner || !host || !host->Permitted(*runner)) {
    lua_pushnil(L);
    return 1;
  }

  ScriptTaskSpec spec;
  const char *cmd = luaL_checkstring(L, 1);
  spec.command = cmd ? cmd : "";

  int cb_idx = -1;

  if (lua_istable(L, 2)) {
    int len = (int)lua_rawlen(L, 2);
    for (int i = 1; i <= len; ++i) {
      lua_rawgeti(L, 2, i);
      if (const char *s = lua_tostring(L, -1)) {
        spec.args.push_back(s);
      }
      lua_pop(L, 1);
    }
  } else if (lua_isfunction(L, 2)) {
    cb_idx = 2;
  }

  if (cb_idx == -1 && lua_isfunction(L, 3)) {
    cb_idx = 3;
  } else if (lua_istable(L, 3)) {
    lua_getfield(L, 3, "cwd");
    if (lua_isstring(L, -1)) spec.cwd = lua_tostring(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, 3, "timeout_ms");
    if (lua_isinteger(L, -1)) spec.timeout_ms = lua_tointeger(L, -1);
    lua_pop(L, 1);
  }

  if (cb_idx == -1 && lua_isfunction(L, 4)) {
    cb_idx = 4;
  }

  int cb_ref = -1;
  if (cb_idx > 0) {
    lua_pushvalue(L, cb_idx);
    cb_ref = luaL_ref(L, LUA_REGISTRYINDEX);
  }

  int task_id = host->Submit(runner, UmkaHostApi::GetActiveWindow(), MakeScriptTaskRequest(std::move(spec)), cb_ref);
  if (task_id > 0) {
    lua_pushinteger(L, task_id);
  } else {
    if (cb_ref != -1) luaL_unref(L, LUA_REGISTRYINDEX, cb_ref);
    lua_pushnil(L);
  }
  return 1;
}

static int Lua_TasksCancel(lua_State *L)
{
  int task_id = (int)luaL_checkinteger(L, 1);
  TaskHost *host = UmkaHostApi::GetTaskHost();
  bool ok = host && host->Cancel(task_id);
  lua_pushboolean(L, ok);
  return 1;
}

static int Lua_TasksIsRunning(lua_State *L)
{
  int task_id = (int)luaL_checkinteger(L, 1);
  TaskHost *host = UmkaHostApi::GetTaskHost();
  bool ok = host && host->IsRunning(task_id);
  lua_pushboolean(L, ok);
  return 1;
}

static const luaL_Reg tasks_funcs[] = {
  {"permitted", Lua_TasksPermitted},
  {"spawn", Lua_TasksSpawn},
  {"execute", Lua_TasksExecute},
  {"cancel", Lua_TasksCancel},
  {"isRunning", Lua_TasksIsRunning},
  {"is_running", Lua_TasksIsRunning},
  {nullptr, nullptr}
};

static int luaopen_tasks(lua_State *L)
{
  luaL_newlib(L, tasks_funcs);
  return 1;
}

bool RegisterTasksModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.tasks", luaopen_tasks, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "tasks", luaopen_tasks, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== async and process modules ====================
//
// Plain Lua on top of redactor.tasks. An operation is a function that takes a
// `resume` callback and starts the work; async.await yields it, and the driver
// starts it and resumes the coroutine with the results once they arrive.
// process.exec is the operation for one command: resume(exitCode, output).
static const char *ASYNC_MODULE_SOURCE = R"lua(
  local tasks = require("redactor.tasks")
  local async, process = {}, {}

  local function step(co, ...)
    local ok, op = coroutine.resume(co, ...)
    if not ok then error(op, 0) end
    if coroutine.status(co) == "suspended" then
      op(function(...) step(co, ...) end)
    end
  end

  -- Runs fn as a coroutine. It returns once fn yields or finishes; the rest
  -- of fn runs when the operation it awaits completes.
  function async.run(fn, ...)
    step(coroutine.create(fn), ...)
  end

  -- Inside async.run: waits for an operation and returns its results.
  function async.await(op)
    if not coroutine.isyieldable() then
      error("async.await must be called inside async.run", 2)
    end
    if type(op) ~= "function" then
      error("async.await expects an operation, such as process.exec(...)", 2)
    end
    return coroutine.yield(op)
  end

  -- An operation running `cmd`: resumes with (exitCode, output). exitCode is
  -- -1 when the process could not be started (for example, no permission).
  function process.exec(cmd, args, opts)
    return function(resume)
      local id = tasks.execute(cmd, args or {}, opts or {}, function(code, output)
        resume(code, output)
      end)
      if not id then resume(-1, "process could not be started (check the tasks permission)") end
    end
  end

  package.loaded["redactor.async"] = async
  package.loaded["async"] = async
  package.loaded["redactor.process"] = process
  package.loaded["process"] = process
)lua";

bool RegisterAsyncModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  if (luaL_dostring(runner.L, ASYNC_MODULE_SOURCE) != LUA_OK) {
    runner.last_error = lua_tostring(runner.L, -1);
    lua_pop(runner.L, 1);
    return false;
  }
  return true;
}

// ==================== decorations module ====================

static uint32_t Lua_ExtractColor(lua_State *L, int idx, uint32_t fallback = 0)
{
  if (lua_isinteger(L, idx) || lua_isnumber(L, idx)) {
    return (uint32_t)lua_tointeger(L, idx);
  }
  if (lua_isstring(L, idx)) {
    return ParseDecorationColor(lua_tostring(L, idx), fallback);
  }
  return fallback;
}

static int Lua_DecorationsPermitted(lua_State *L)
{
  lua_pushboolean(L, 1);
  return 1;
}

static int Lua_DecorationsSet(lua_State *L)
{
  const char *file_path = luaL_optstring(L, 1, "");
  std::string collection_id = "default";
  int table_idx = 2;

  if (lua_istable(L, 2) && (lua_isnoneornil(L, 3))) {
    table_idx = 2;
  } else {
    if (lua_isstring(L, 2)) {
      collection_id = lua_tostring(L, 2);
    }
    table_idx = 3;
  }

  std::vector<Decoration> decs;
  if (lua_istable(L, table_idx)) {
    lua_Integer n = luaL_len(L, table_idx);
    for (lua_Integer i = 1; i <= n; ++i) {
      lua_rawgeti(L, table_idx, i);
      if (lua_istable(L, -1)) {
        Decoration d;

        // line
        lua_getfield(L, -1, "line");
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          lua_getfield(L, -1, "startLine");
          if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            lua_getfield(L, -1, "start_line");
          }
        }
        d.line = (int)luaL_optinteger(L, -1, 0);
        lua_pop(L, 1);

        // column / col
        lua_getfield(L, -1, "column");
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          lua_getfield(L, -1, "col");
          if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            lua_getfield(L, -1, "startCol");
            if (lua_isnil(L, -1)) {
              lua_pop(L, 1);
              lua_getfield(L, -1, "start_col");
            }
          }
        }
        d.column = (int)luaL_optinteger(L, -1, 0);
        lua_pop(L, 1);

        // kind
        lua_getfield(L, -1, "kind");
        if (lua_isinteger(L, -1)) {
          int k = (int)lua_tointeger(L, -1);
          d.kind = (DecorationKind)(k >= 1 && k <= 4 ? k : 1);
        } else if (lua_isstring(L, -1)) {
          std::string ks = lua_tostring(L, -1);
          std::transform(ks.begin(), ks.end(), ks.begin(), ::tolower);
          if (ks == "line_background" || ks == "linebackground" || ks == "line") d.kind = DecorationKind::LINE_BACKGROUND;
          else if (ks == "gutter_icon" || ks == "guttericon" || ks == "gutter") d.kind = DecorationKind::GUTTER_ICON;
          else if (ks == "eol_text" || ks == "eoltext" || ks == "eol" || ks == "virtual_text" || ks == "virtualtext") d.kind = DecorationKind::EOL_TEXT;
          else if (ks == "inlay_hint" || ks == "inlayhint" || ks == "inlay") d.kind = DecorationKind::INLAY_HINT;
          else d.kind = DecorationKind::LINE_BACKGROUND;
        } else {
          d.kind = DecorationKind::LINE_BACKGROUND;
        }
        lua_pop(L, 1);

        // text / label / icon
        lua_getfield(L, -1, "text");
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          lua_getfield(L, -1, "label");
          if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            lua_getfield(L, -1, "icon");
          }
        }
        if (const char *txt = lua_tostring(L, -1)) {
          d.text = txt;
        }
        lua_pop(L, 1);

        // color / fg
        lua_getfield(L, -1, "color");
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          lua_getfield(L, -1, "fg");
        }
        d.color = Lua_ExtractColor(L, -1, 0);
        lua_pop(L, 1);

        // background / bg
        lua_getfield(L, -1, "background");
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          lua_getfield(L, -1, "bg");
        }
        d.background = Lua_ExtractColor(L, -1, 0);
        lua_pop(L, 1);

        decs.push_back(std::move(d));
      }
      lua_pop(L, 1);
    }
  }

  bool ok = UmkaHostApi::SetDecorations(file_path, collection_id, decs);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_DecorationsClear(lua_State *L)
{
  if (lua_isnoneornil(L, 1)) {
    bool ok = UmkaHostApi::ClearAllDecorations();
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
  }
  const char *file_path = luaL_optstring(L, 1, "");
  const char *collection_id = luaL_optstring(L, 2, "");
  bool ok = UmkaHostApi::ClearDecorations(file_path, collection_id);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_DecorationsClearAll(lua_State *L)
{
  const char *collection_id = luaL_optstring(L, 1, "");
  bool ok = UmkaHostApi::ClearAllDecorations(collection_id);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_DecorationsGet(lua_State *L)
{
  const char *file_path = luaL_optstring(L, 1, "");
  const char *collection_id = luaL_optstring(L, 2, "");
  std::vector<Decoration> decs = UmkaHostApi::GetDecorations(file_path, collection_id);

  lua_createtable(L, (int)decs.size(), 0);
  for (size_t i = 0; i < decs.size(); ++i) {
    const auto &d = decs[i];
    lua_createtable(L, 0, 6);
    lua_pushinteger(L, d.line);
    lua_setfield(L, -2, "line");
    lua_pushinteger(L, d.column);
    lua_setfield(L, -2, "column");
    lua_pushinteger(L, (int)d.kind);
    lua_setfield(L, -2, "kind");
    lua_pushstring(L, d.text.c_str());
    lua_setfield(L, -2, "text");
    lua_pushinteger(L, (lua_Integer)d.color);
    lua_setfield(L, -2, "color");
    lua_pushinteger(L, (lua_Integer)d.background);
    lua_setfield(L, -2, "background");

    lua_rawseti(L, -2, (lua_Integer)(i + 1));
  }
  return 1;
}

static int Lua_DecorationsGetAll(lua_State *L)
{
  const char *file_path = luaL_optstring(L, 1, "");
  std::vector<Decoration> decs = UmkaHostApi::GetDecorations(file_path, "");

  lua_createtable(L, (int)decs.size(), 0);
  for (size_t i = 0; i < decs.size(); ++i) {
    const auto &d = decs[i];
    lua_createtable(L, 0, 6);
    lua_pushinteger(L, d.line);
    lua_setfield(L, -2, "line");
    lua_pushinteger(L, d.column);
    lua_setfield(L, -2, "column");
    lua_pushinteger(L, (int)d.kind);
    lua_setfield(L, -2, "kind");
    lua_pushstring(L, d.text.c_str());
    lua_setfield(L, -2, "text");
    lua_pushinteger(L, (lua_Integer)d.color);
    lua_setfield(L, -2, "color");
    lua_pushinteger(L, (lua_Integer)d.background);
    lua_setfield(L, -2, "background");

    lua_rawseti(L, -2, (lua_Integer)(i + 1));
  }
  return 1;
}

static int Lua_DecorationsSetLineBackground(lua_State *L)
{
  const char *file_path = luaL_optstring(L, 1, "");
  std::string col = "default";
  int line = 0;
  uint32_t color = 0;

  if (lua_isnumber(L, 2)) {
    line = (int)lua_tointeger(L, 2);
    color = Lua_ExtractColor(L, 3, 0);
  } else {
    col = luaL_optstring(L, 2, "default");
    line = (int)luaL_checkinteger(L, 3);
    color = Lua_ExtractColor(L, 4, 0);
  }

  Decoration d;
  d.line = line;
  d.kind = DecorationKind::LINE_BACKGROUND;
  d.color = color;
  bool ok = UmkaHostApi::AddDecoration(file_path, col, d);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_DecorationsSetGutterIcon(lua_State *L)
{
  const char *file_path = luaL_optstring(L, 1, "");
  std::string col = "default";
  int line = 0;
  const char *icon = "";
  uint32_t color = 0xFFFFFFFF;

  if (lua_isnumber(L, 2)) {
    line = (int)lua_tointeger(L, 2);
    icon = luaL_optstring(L, 3, "");
    color = Lua_ExtractColor(L, 4, 0xFFFFFFFF);
  } else {
    col = luaL_optstring(L, 2, "default");
    line = (int)luaL_checkinteger(L, 3);
    icon = luaL_optstring(L, 4, "");
    color = Lua_ExtractColor(L, 5, 0xFFFFFFFF);
  }

  Decoration d;
  d.line = line;
  d.kind = DecorationKind::GUTTER_ICON;
  d.text = icon ? icon : "";
  d.color = color;
  bool ok = UmkaHostApi::AddDecoration(file_path, col, d);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_DecorationsSetEolText(lua_State *L)
{
  const char *file_path = luaL_optstring(L, 1, "");
  std::string col = "default";
  int line = 0;
  const char *text = "";
  uint32_t color = 0;

  if (lua_isnumber(L, 2)) {
    line = (int)lua_tointeger(L, 2);
    text = luaL_optstring(L, 3, "");
    color = Lua_ExtractColor(L, 4, 0);
  } else {
    col = luaL_optstring(L, 2, "default");
    line = (int)luaL_checkinteger(L, 3);
    text = luaL_optstring(L, 4, "");
    color = Lua_ExtractColor(L, 5, 0);
  }

  Decoration d;
  d.line = line;
  d.kind = DecorationKind::EOL_TEXT;
  d.text = text ? text : "";
  d.color = color;
  bool ok = UmkaHostApi::AddDecoration(file_path, col, d);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_DecorationsSetInlayHint(lua_State *L)
{
  const char *file_path = luaL_optstring(L, 1, "");
  std::string col = "default";
  int line = 0;
  int column = 0;
  const char *text = "";
  uint32_t color = 0;
  uint32_t background = 0;

  if (lua_isnumber(L, 2)) {
    line = (int)lua_tointeger(L, 2);
    column = (int)luaL_optinteger(L, 3, 0);
    text = luaL_optstring(L, 4, "");
    color = Lua_ExtractColor(L, 5, 0);
    background = Lua_ExtractColor(L, 6, 0);
  } else {
    col = luaL_optstring(L, 2, "default");
    line = (int)luaL_checkinteger(L, 3);
    column = (int)luaL_optinteger(L, 4, 0);
    text = luaL_optstring(L, 5, "");
    color = Lua_ExtractColor(L, 6, 0);
    background = Lua_ExtractColor(L, 7, 0);
  }

  Decoration d;
  d.line = line;
  d.column = column;
  d.kind = DecorationKind::INLAY_HINT;
  d.text = text ? text : "";
  d.color = color;
  d.background = background;
  bool ok = UmkaHostApi::AddDecoration(file_path, col, d);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static const luaL_Reg decorations_funcs[] = {
  {"permitted", Lua_DecorationsPermitted},
  {"set", Lua_DecorationsSet},
  {"clear", Lua_DecorationsClear},
  {"clearAll", Lua_DecorationsClearAll},
  {"clear_all", Lua_DecorationsClearAll},
  {"get", Lua_DecorationsGet},
  {"getAll", Lua_DecorationsGetAll},
  {"get_all", Lua_DecorationsGetAll},
  {"setLineBackground", Lua_DecorationsSetLineBackground},
  {"set_line_background", Lua_DecorationsSetLineBackground},
  {"setGutterIcon", Lua_DecorationsSetGutterIcon},
  {"set_gutter_icon", Lua_DecorationsSetGutterIcon},
  {"setEolText", Lua_DecorationsSetEolText},
  {"set_eol_text", Lua_DecorationsSetEolText},
  {"setInlayHint", Lua_DecorationsSetInlayHint},
  {"set_inlay_hint", Lua_DecorationsSetInlayHint},
  {nullptr, nullptr}
};

static int luaopen_decorations(lua_State *L)
{
  luaL_newlib(L, decorations_funcs);
  return 1;
}

bool RegisterDecorationsModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.decorations", luaopen_decorations, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "decorations", luaopen_decorations, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== events module ====================

static int Lua_EventsPermitted(lua_State *L)
{
  lua_pushboolean(L, 1);
  return 1;
}

static int Lua_EventsAddListener(lua_State *L, int kind)
{
  luaL_checktype(L, 1, LUA_TFUNCTION);
  RefCnt<LuaRunner> runner = LuaHostApi::GetActiveRunner().Lock();
  if (!runner) {
    runner = GetCurrentRunner(L);
  }
  if (!runner) {
    lua_pushboolean(L, 0);
    return 1;
  }
  lua_pushvalue(L, 1);
  int ref = luaL_ref(L, LUA_REGISTRYINDEX);
  runner->event_callbacks.push_back({kind, ref});
  lua_pushboolean(L, 1);
  return 1;
}

static int Lua_EventsOnDidOpen(lua_State *L)
{
  return Lua_EventsAddListener(L, (int)UmkaHostApi::DocumentEventKind::DID_OPEN);
}

static int Lua_EventsOnDidChange(lua_State *L)
{
  return Lua_EventsAddListener(L, (int)UmkaHostApi::DocumentEventKind::DID_CHANGE);
}

static int Lua_EventsOnDidSave(lua_State *L)
{
  return Lua_EventsAddListener(L, (int)UmkaHostApi::DocumentEventKind::DID_SAVE);
}

static int Lua_EventsOnDidChangeActive(lua_State *L)
{
  return Lua_EventsAddListener(L, (int)UmkaHostApi::DocumentEventKind::DID_CHANGE_ACTIVE);
}

static int Lua_EventsOnKey(lua_State *L)
{
  return Lua_EventsAddListener(L, LuaRunner::KEY_EVENT_KIND);
}

static int Lua_EventsGetLastPath(lua_State *L)
{
  std::string p = UmkaHostApi::GetLastDocumentEvent().path;
  lua_pushlstring(L, p.data(), p.size());
  return 1;
}

static int Lua_EventsGetLastKind(lua_State *L)
{
  int k = (int)UmkaHostApi::GetLastDocumentEvent().kind;
  lua_pushinteger(L, k);
  return 1;
}

static int Lua_EventsGetLastEvent(lua_State *L)
{
  UmkaHostApi::DocumentEvent ev = UmkaHostApi::GetLastDocumentEvent();
  if (ev.path.empty() && ev.kind == (UmkaHostApi::DocumentEventKind)0) {
    lua_pushnil(L);
    return 1;
  }
  lua_newtable(L);
  lua_pushinteger(L, (int)ev.kind);
  lua_setfield(L, -2, "kind_id");
  const char *kstr = "did_open";
  if (ev.kind == UmkaHostApi::DocumentEventKind::DID_CHANGE) kstr = "did_change";
  else if (ev.kind == UmkaHostApi::DocumentEventKind::DID_SAVE) kstr = "did_save";
  else if (ev.kind == UmkaHostApi::DocumentEventKind::DID_CHANGE_ACTIVE) kstr = "did_change_active";
  lua_pushstring(L, kstr);
  lua_setfield(L, -2, "kind");
  lua_pushlstring(L, ev.path.data(), ev.path.size());
  lua_setfield(L, -2, "path");
  return 1;
}

static const luaL_Reg events_funcs[] = {
  {"permitted", Lua_EventsPermitted},
  {"onDidOpen", Lua_EventsOnDidOpen},
  {"onDidOpenTextDocument", Lua_EventsOnDidOpen},
  {"on_did_open", Lua_EventsOnDidOpen},
  {"on_did_open_text_document", Lua_EventsOnDidOpen},
  {"onDidChange", Lua_EventsOnDidChange},
  {"onDidChangeTextDocument", Lua_EventsOnDidChange},
  {"on_did_change", Lua_EventsOnDidChange},
  {"on_did_change_text_document", Lua_EventsOnDidChange},
  {"onDidSave", Lua_EventsOnDidSave},
  {"onDidSaveTextDocument", Lua_EventsOnDidSave},
  {"on_did_save", Lua_EventsOnDidSave},
  {"on_did_save_text_document", Lua_EventsOnDidSave},
  {"onDidChangeActiveEditor", Lua_EventsOnDidChangeActive},
  {"onDidChangeActive", Lua_EventsOnDidChangeActive},
  {"on_did_change_active_editor", Lua_EventsOnDidChangeActive},
  {"on_did_change_active", Lua_EventsOnDidChangeActive},
  // Buffer names from the issue: the same listeners as onDidOpen/Change/Save.
  {"on_buffer_open", Lua_EventsOnDidOpen},
  {"onBufferOpen", Lua_EventsOnDidOpen},
  {"on_buffer_edit", Lua_EventsOnDidChange},
  {"onBufferEdit", Lua_EventsOnDidChange},
  {"on_buffer_save", Lua_EventsOnDidSave},
  {"onBufferSave", Lua_EventsOnDidSave},
  // Observe-only: called with the key name on key-down, e.g. "ctrl+s".
  {"onKey", Lua_EventsOnKey},
  {"on_key", Lua_EventsOnKey},
  {"getLastEvent", Lua_EventsGetLastEvent},
  {"get_last_event", Lua_EventsGetLastEvent},
  {"getLastPath", Lua_EventsGetLastPath},
  {"get_last_path", Lua_EventsGetLastPath},
  {"getLastKind", Lua_EventsGetLastKind},
  {"get_last_kind", Lua_EventsGetLastKind},
  {nullptr, nullptr}
};

static int luaopen_events(lua_State *L)
{
  luaL_newlib(L, events_funcs);
  return 1;
}

bool RegisterEventsModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.events", luaopen_events, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "events", luaopen_events, 1);
  lua_pop(runner.L, 1);
  return true;
}

// ==================== sqlite module ====================

static void BindParamsIfAny(lua_State *L, int params_idx, sqlite3_stmt *stmt)
{
  if (!lua_istable(L, params_idx)) return;
  int abs_idx = lua_absindex(L, params_idx);
  lua_pushnil(L);
  while (lua_next(L, abs_idx) != 0) {
    int bind_index = -1;
    if (lua_isinteger(L, -2)) {
      bind_index = (int)lua_tointeger(L, -2);
    } else if (lua_isstring(L, -2)) {
      const char *k = lua_tostring(L, -2);
      std::string param_name = (k[0] == ':' || k[0] == '@' || k[0] == '$') ? std::string(k) : ":" + std::string(k);
      bind_index = sqlite3_bind_parameter_index(stmt, param_name.c_str());
    }

    if (bind_index > 0) {
      int val_type = lua_type(L, -1);
      if (val_type == LUA_TNIL) {
        sqlite3_bind_null(stmt, bind_index);
      } else if (val_type == LUA_TBOOLEAN) {
        sqlite3_bind_int(stmt, bind_index, lua_toboolean(L, -1));
      } else if (val_type == LUA_TNUMBER) {
        if (lua_isinteger(L, -1)) {
          sqlite3_bind_int64(stmt, bind_index, (sqlite3_int64)lua_tointeger(L, -1));
        } else {
          sqlite3_bind_double(stmt, bind_index, lua_tonumber(L, -1));
        }
      } else if (val_type == LUA_TSTRING) {
        size_t len = 0;
        const char *s = lua_tolstring(L, -1, &len);
        sqlite3_bind_text(stmt, bind_index, s, (int)len, SQLITE_TRANSIENT);
      }
    }
    lua_pop(L, 1);
  }
}

static int Lua_SqlitePermitted(lua_State *L)
{
  RefCnt<LuaRunner> runner = GetCurrentRunner(L);
  bool ok = runner && SqliteHostApi::Permitted(*runner);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_SqliteOpen(lua_State *L)
{
  RefCnt<LuaRunner> runner = GetCurrentRunner(L);
  if (!runner || !SqliteHostApi::Permitted(*runner)) {
    Doctor::LogWarning("sqlite: Lua plugin '%s' does not have 'sqlite' permission", runner ? runner->plugin_name.c_str() : "unknown");
    lua_pushinteger(L, -1);
    lua_pushstring(L, "Permission denied: 'sqlite' or 'database' permission required");
    return 2;
  }
  const char *path = luaL_checkstring(L, 1);
  std::string ws = UmkaHostApi::GetWorkspaceRoot();
  std::string err;
  int handle = SqliteHostApi::Open(runner.get(), path ? path : "", ws, err);
  lua_pushinteger(L, handle);
  if (handle <= 0) {
    lua_pushstring(L, err.c_str());
    return 2;
  }
  return 1;
}

static int Lua_SqliteClose(lua_State *L)
{
  int handle = (int)luaL_checkinteger(L, 1);
  bool ok = SqliteHostApi::Close(handle);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_SqliteIsOpen(lua_State *L)
{
  int handle = (int)luaL_checkinteger(L, 1);
  bool ok = SqliteHostApi::IsOpen(handle);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

static int Lua_SqliteLastError(lua_State *L)
{
  int handle = (int)luaL_checkinteger(L, 1);
  std::string err = SqliteHostApi::GetLastError(handle);
  lua_pushstring(L, err.c_str());
  return 1;
}

static int Lua_SqliteExecute(lua_State *L)
{
  RefCnt<LuaRunner> runner = GetCurrentRunner(L);
  if (!runner || !SqliteHostApi::Permitted(*runner)) {
    lua_createtable(L, 0, 4);
    lua_pushboolean(L, 0); lua_setfield(L, -2, "success");
    lua_pushinteger(L, 0); lua_setfield(L, -2, "rows_affected");
    lua_pushinteger(L, 0); lua_setfield(L, -2, "last_insert_rowid");
    lua_pushstring(L, "Permission denied: 'sqlite' or 'database' permission required"); lua_setfield(L, -2, "error");
    return 1;
  }
  int handle = (int)luaL_checkinteger(L, 1);
  const char *sql = luaL_checkstring(L, 2);
  sqlite3 *db = SqliteHostApi::GetDb(handle);
  if (!db) {
    lua_createtable(L, 0, 4);
    lua_pushboolean(L, 0); lua_setfield(L, -2, "success");
    lua_pushinteger(L, 0); lua_setfield(L, -2, "rows_affected");
    lua_pushinteger(L, 0); lua_setfield(L, -2, "last_insert_rowid");
    lua_pushstring(L, "Invalid or closed sqlite handle"); lua_setfield(L, -2, "error");
    return 1;
  }

  if (lua_gettop(L) >= 3 && lua_istable(L, 3)) {
    sqlite3_stmt *stmt = nullptr;
    int rc = sqlite3_prepare_v2(db, sql ? sql : "", -1, &stmt, nullptr);
    if (rc != SQLITE_OK) {
      lua_createtable(L, 0, 4);
      lua_pushboolean(L, 0); lua_setfield(L, -2, "success");
      lua_pushinteger(L, 0); lua_setfield(L, -2, "rows_affected");
      lua_pushinteger(L, 0); lua_setfield(L, -2, "last_insert_rowid");
      lua_pushstring(L, sqlite3_errmsg(db)); lua_setfield(L, -2, "error");
      return 1;
    }
    BindParamsIfAny(L, 3, stmt);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    bool ok = (rc == SQLITE_DONE || rc == SQLITE_ROW);
    lua_createtable(L, 0, 4);
    lua_pushboolean(L, ok ? 1 : 0); lua_setfield(L, -2, "success");
    lua_pushinteger(L, sqlite3_changes(db)); lua_setfield(L, -2, "rows_affected");
    lua_pushinteger(L, (lua_Integer)sqlite3_last_insert_rowid(db)); lua_setfield(L, -2, "last_insert_rowid");
    lua_pushstring(L, ok ? "" : sqlite3_errmsg(db)); lua_setfield(L, -2, "error");
    return 1;
  }

  SqliteExecResult res = SqliteHostApi::Execute(handle, sql ? sql : "");
  lua_createtable(L, 0, 4);
  lua_pushboolean(L, res.success ? 1 : 0); lua_setfield(L, -2, "success");
  lua_pushinteger(L, res.rows_affected); lua_setfield(L, -2, "rows_affected");
  lua_pushinteger(L, (lua_Integer)res.last_insert_rowid); lua_setfield(L, -2, "last_insert_rowid");
  lua_pushstring(L, res.error.c_str()); lua_setfield(L, -2, "error");
  return 1;
}

static int Lua_SqliteQuery(lua_State *L)
{
  RefCnt<LuaRunner> runner = GetCurrentRunner(L);
  if (!runner || !SqliteHostApi::Permitted(*runner)) {
    lua_createtable(L, 0, 3);
    lua_newtable(L); lua_setfield(L, -2, "columns");
    lua_newtable(L); lua_setfield(L, -2, "rows");
    lua_pushstring(L, "Permission denied: 'sqlite' or 'database' permission required"); lua_setfield(L, -2, "error");
    return 1;
  }
  int handle = (int)luaL_checkinteger(L, 1);
  const char *sql = luaL_checkstring(L, 2);
  sqlite3 *db = SqliteHostApi::GetDb(handle);
  if (!db) {
    lua_createtable(L, 0, 3);
    lua_newtable(L); lua_setfield(L, -2, "columns");
    lua_newtable(L); lua_setfield(L, -2, "rows");
    lua_pushstring(L, "Invalid or closed sqlite handle"); lua_setfield(L, -2, "error");
    return 1;
  }

  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2(db, sql ? sql : "", -1, &stmt, nullptr) != SQLITE_OK) {
    lua_createtable(L, 0, 3);
    lua_newtable(L); lua_setfield(L, -2, "columns");
    lua_newtable(L); lua_setfield(L, -2, "rows");
    lua_pushstring(L, sqlite3_errmsg(db)); lua_setfield(L, -2, "error");
    return 1;
  }

  if (lua_gettop(L) >= 3 && lua_istable(L, 3)) {
    BindParamsIfAny(L, 3, stmt);
  }

  int cols = sqlite3_column_count(stmt);
  lua_createtable(L, 0, 3);

  lua_createtable(L, cols, 0);
  for (int i = 0; i < cols; i++) {
    const char *name = sqlite3_column_name(stmt, i);
    lua_pushstring(L, name ? name : "");
    lua_rawseti(L, -2, i + 1);
  }
  lua_setfield(L, -2, "columns");

  lua_newtable(L);
  int row_idx = 1;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    lua_createtable(L, cols, 0);
    for (int i = 0; i < cols; i++) {
      int type = sqlite3_column_type(stmt, i);
      if (type == SQLITE_NULL) {
        lua_pushnil(L);
      } else if (type == SQLITE_INTEGER) {
        lua_pushinteger(L, (lua_Integer)sqlite3_column_int64(stmt, i));
      } else if (type == SQLITE_FLOAT) {
        lua_pushnumber(L, sqlite3_column_double(stmt, i));
      } else {
        const unsigned char *text = sqlite3_column_text(stmt, i);
        int bytes = sqlite3_column_bytes(stmt, i);
        lua_pushlstring(L, text ? (const char*)text : "", bytes);
      }
      lua_rawseti(L, -2, i + 1);
    }
    lua_rawseti(L, -2, row_idx++);
  }
  lua_setfield(L, -2, "rows");
  lua_pushstring(L, ""); lua_setfield(L, -2, "error");

  sqlite3_finalize(stmt);
  return 1;
}

static int Lua_SqliteQueryObjects(lua_State *L)
{
  RefCnt<LuaRunner> runner = GetCurrentRunner(L);
  if (!runner || !SqliteHostApi::Permitted(*runner)) {
    lua_newtable(L);
    return 1;
  }
  int handle = (int)luaL_checkinteger(L, 1);
  const char *sql = luaL_checkstring(L, 2);
  sqlite3 *db = SqliteHostApi::GetDb(handle);
  if (!db) {
    lua_newtable(L);
    return 1;
  }

  sqlite3_stmt *stmt = nullptr;
  if (sqlite3_prepare_v2(db, sql ? sql : "", -1, &stmt, nullptr) != SQLITE_OK) {
    lua_newtable(L);
    return 1;
  }

  if (lua_gettop(L) >= 3 && lua_istable(L, 3)) {
    BindParamsIfAny(L, 3, stmt);
  }

  int cols = sqlite3_column_count(stmt);
  std::vector<std::string> col_names(cols);
  for (int i = 0; i < cols; i++) {
    const char *name = sqlite3_column_name(stmt, i);
    col_names[i] = name ? name : "";
  }

  lua_newtable(L);
  int row_idx = 1;
  while (sqlite3_step(stmt) == SQLITE_ROW) {
    lua_createtable(L, 0, cols);
    for (int i = 0; i < cols; i++) {
      int type = sqlite3_column_type(stmt, i);
      if (type == SQLITE_NULL) {
        lua_pushnil(L);
      } else if (type == SQLITE_INTEGER) {
        lua_pushinteger(L, (lua_Integer)sqlite3_column_int64(stmt, i));
      } else if (type == SQLITE_FLOAT) {
        lua_pushnumber(L, sqlite3_column_double(stmt, i));
      } else {
        const unsigned char *text = sqlite3_column_text(stmt, i);
        int bytes = sqlite3_column_bytes(stmt, i);
        lua_pushlstring(L, text ? (const char*)text : "", bytes);
      }
      lua_setfield(L, -2, col_names[i].c_str());
    }
    lua_rawseti(L, -2, row_idx++);
  }

  sqlite3_finalize(stmt);
  return 1;
}

static int Lua_SqliteQueryJson(lua_State *L)
{
  int handle = (int)luaL_checkinteger(L, 1);
  const char *sql = luaL_checkstring(L, 2);
  std::string err;
  std::string json = SqliteHostApi::QueryJson(handle, sql ? sql : "", err);
  lua_pushstring(L, json.c_str());
  if (!err.empty()) {
    lua_pushstring(L, err.c_str());
    return 2;
  }
  return 1;
}

static int Lua_SqliteTables(lua_State *L)
{
  int handle = (int)luaL_checkinteger(L, 1);
  std::vector<std::string> tbls = SqliteHostApi::GetTables(handle);
  lua_createtable(L, (int)tbls.size(), 0);
  for (size_t i = 0; i < tbls.size(); i++) {
    lua_pushstring(L, tbls[i].c_str());
    lua_rawseti(L, -2, (int)i + 1);
  }
  return 1;
}

static int Lua_SqliteSchema(lua_State *L)
{
  int handle = (int)luaL_checkinteger(L, 1);
  const char *table = luaL_checkstring(L, 2);
  std::string ddl = SqliteHostApi::GetTableSchema(handle, table ? table : "");
  lua_pushstring(L, ddl.c_str());
  return 1;
}

static int Lua_SqliteTableInfo(lua_State *L)
{
  int handle = (int)luaL_checkinteger(L, 1);
  const char *table = luaL_checkstring(L, 2);
  std::vector<SqliteColumnDef> cols = SqliteHostApi::GetTableColumns(handle, table ? table : "");
  lua_createtable(L, (int)cols.size(), 0);
  for (size_t i = 0; i < cols.size(); i++) {
    lua_createtable(L, 0, 5);
    lua_pushstring(L, cols[i].name.c_str()); lua_setfield(L, -2, "name");
    lua_pushstring(L, cols[i].type.c_str()); lua_setfield(L, -2, "type");
    lua_pushboolean(L, cols[i].not_null ? 1 : 0); lua_setfield(L, -2, "not_null");
    lua_pushstring(L, cols[i].default_val.c_str()); lua_setfield(L, -2, "default_val");
    lua_pushboolean(L, cols[i].is_pk ? 1 : 0); lua_setfield(L, -2, "is_pk");
    lua_rawseti(L, -2, (int)i + 1);
  }
  return 1;
}

static int Lua_SqliteQueryCsv(lua_State *L)
{
  RefCnt<LuaRunner> runner = g_call.active_runner.Lock();
  if (!runner || !SqliteHostApi::Permitted(*runner)) {
    lua_pushstring(L, "");
    lua_pushinteger(L, 0);
    lua_pushinteger(L, 0);
    lua_pushstring(L, "Permission denied: 'sqlite' or 'database' required");
    return 4;
  }
  int handle = (int)luaL_checkinteger(L, 1);
  const char *sql = luaL_checkstring(L, 2);
  std::string err;
  int rows = 0;
  int cols = 0;
  std::string csv = SqliteHostApi::QueryCsv(handle, sql ? sql : "", err, rows, cols);
  lua_pushstring(L, csv.c_str());
  lua_pushinteger(L, rows);
  lua_pushinteger(L, cols);
  if (!err.empty()) {
    lua_pushstring(L, err.c_str());
  } else {
    lua_pushnil(L);
  }
  return 4;
}

static const luaL_Reg sqlite_funcs[] = {
  {"permitted", Lua_SqlitePermitted},
  {"open", Lua_SqliteOpen},
  {"close", Lua_SqliteClose},
  {"isOpen", Lua_SqliteIsOpen},
  {"is_open", Lua_SqliteIsOpen},
  {"lastError", Lua_SqliteLastError},
  {"last_error", Lua_SqliteLastError},
  {"execute", Lua_SqliteExecute},
  {"query", Lua_SqliteQuery},
  {"queryObjects", Lua_SqliteQueryObjects},
  {"query_objects", Lua_SqliteQueryObjects},
  {"queryCsv", Lua_SqliteQueryCsv},
  {"query_csv", Lua_SqliteQueryCsv},
  {"queryJson", Lua_SqliteQueryJson},
  {"query_json", Lua_SqliteQueryJson},
  {"tables", Lua_SqliteTables},
  {"schema", Lua_SqliteSchema},
  {"tableInfo", Lua_SqliteTableInfo},
  {"table_info", Lua_SqliteTableInfo},
  {nullptr, nullptr}
};

static int luaopen_sqlite(lua_State *L)
{
  luaL_newlib(L, sqlite_funcs);
  return 1;
}

bool RegisterSqliteModule(LuaRunner &runner)
{
  if (!runner.L) return false;
  luaL_requiref(runner.L, "redactor.sqlite", luaopen_sqlite, 1);
  lua_pop(runner.L, 1);
  luaL_requiref(runner.L, "sqlite", luaopen_sqlite, 1);
  lua_pop(runner.L, 1);
  return true;
}

} // namespace LuaHostApi

