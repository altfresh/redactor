#include "LuaHostApi.hpp"
#include "Notify.hpp"
#include "UmkaHostApi.hpp"
#include "Doctor/Doctor.hpp"
#include "UI/DeclarativeUi.hpp"
#include "TextEngine/Buffer.hpp"
#include "GitHost.hpp"
#include <algorithm>
#include <charconv>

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
  // Lets ui.getInputText / setInputText find this plugin's panel inputs outside a panel call.
  RefCnt<LuaRunner> active = g_active_lua_runner.Lock();
  UmkaHostApi::SetActiveLuaPlugin(active ? active->plugin_name : "");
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

static int Lua_OpenDiff(lua_State *L)
{
  const char *title = luaL_checkstring(L, 1);
  const char *patch = luaL_checkstring(L, 2);
  UmkaHostApi::RequestOpenDiff(title ? title : "", patch ? patch : "");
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
  {"openDiff", Lua_OpenDiff},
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
  int handle = (int)luaL_checkinteger(L, 1);
  lua_pushboolean(L, UmkaHostApi::SetPanelRoot(handle) ? 1 : 0);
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

} // namespace LuaHostApi
