#include "LuaHostApi.hpp"
#include "Notify.hpp"
#include "UmkaHostApi.hpp"
#include "Doctor/Doctor.hpp"
#include "UI/DeclarativeUi.hpp"
#include "TextEngine/Buffer.hpp"
#include <algorithm>

extern "C" {
#include "lua.h"
#include "lualib.h"
#include "lauxlib.h"
}

namespace LuaHostApi {

static WeakRef<LuaRunner> g_active_lua_runner;
static std::function<void(RedactorWindow *, DeclarativeWidget, WeakRef<LuaRunner>, std::string)> g_show_lua_modal_fn;

void SetActiveRunner(WeakRef<LuaRunner> runner)
{
  g_active_lua_runner = std::move(runner);
}

WeakRef<LuaRunner> GetActiveRunner()
{
  return g_active_lua_runner;
}

void SetShowModalFn(std::function<void(RedactorWindow *, DeclarativeWidget, WeakRef<LuaRunner>, std::string)> show_modal)
{
  g_show_lua_modal_fn = std::move(show_modal);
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
  int handle = (int)luaL_checkinteger(L, 1);
  const char *on_result = luaL_optstring(L, 2, "");
  RedactorWindow *win = UmkaHostApi::GetActiveWindow();
  bool ok = win && g_show_lua_modal_fn && UmkaHostApi::ValidHandle(handle);
  if (ok) {
    DeclarativeWidget *w = UmkaHostApi::GetWidget(handle);
    if (w) {
      g_show_lua_modal_fn(win, *w, g_active_lua_runner, on_result);
    } else {
      ok = false;
    }
  }
  lua_pushboolean(L, ok ? 1 : 0);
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

} // namespace LuaHostApi
