#include "LuaRunner.hpp"
#include "LuaHostApi.hpp"
#include "SqliteHostApi.hpp"
extern "C" {
#include "lua.h"
#include "lualib.h"
#include "lauxlib.h"
}

LuaRunner::~LuaRunner()
{
  SqliteHostApi::CleanupRunner(this);
  if (L) {
    for (const auto &cb : event_callbacks) {
      if (cb.lua_ref != -1) {
        luaL_unref(L, LUA_REGISTRYINDEX, cb.lua_ref);
      }
    }
    event_callbacks.clear();
    lua_close(L);
    L = nullptr;
  }
}

bool LuaRunner::Init(const std::string &name)
{
  plugin_name = name;
  L = luaL_newstate();
  if (!L) {
    last_error = "luaL_newstate failed";
    return false;
  }

  // Only the libraries a text-transforming plugin needs. io and debug stay
  // closed; os is opened to be cut down below.
  static const luaL_Reg libs[] = {
    {LUA_GNAME, luaopen_base},     {LUA_LOADLIBNAME, luaopen_package}, {LUA_COLIBNAME, luaopen_coroutine},
    {LUA_TABLIBNAME, luaopen_table}, {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math},
    {LUA_UTF8LIBNAME, luaopen_utf8}, {LUA_OSLIBNAME, luaopen_os},
  };
  for (const luaL_Reg &lib : libs) {
    luaL_requiref(L, lib.name, lib.func, 1);
    lua_pop(L, 1);
  }
  // require only finds the host modules (registered in package.loaded), never
  // files or native libraries; load takes source text only (no bytecode).
  const char *restrict_env = R"(
    dofile, loadfile = nil, nil
    package.path, package.cpath, package.loadlib, package.searchpath = "", "", nil, nil
    package.searchers = { package.searchers[1] }
    local plain_load = load
    load = function(chunk, name, _, env) return plain_load(chunk, name, "t", env) end
    local os_full = os
    os = { time = os_full.time, clock = os_full.clock, date = os_full.date, difftime = os_full.difftime }
    package.loaded.os = os
  )";
  if (luaL_dostring(L, restrict_env) != LUA_OK) {
    last_error = lua_tostring(L, -1);
    lua_pop(L, 1);
    return false;
  }

  // The hook finds its runner through the state's extra space.
  *static_cast<LuaRunner **>(lua_getextraspace(L)) = this;
  lua_sethook(L, [](lua_State *state, lua_Debug *) {
    LuaRunner *runner = *static_cast<LuaRunner **>(lua_getextraspace(state));
    if (runner && std::chrono::steady_clock::now() > runner->deadline) {
      luaL_error(state, "script ran for more than %d ms", runner->max_script_ms);
    }
  }, LUA_MASKCOUNT, 10000);

  return true;
}

void LuaRunner::ArmDeadline()
{
  deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(max_script_ms);
}

bool LuaRunner::RegisterHostModules()
{
  if (!L) return false;
  return LuaHostApi::RegisterCommandsModule(*this) &&
         LuaHostApi::RegisterEditorModule(*this) &&
         LuaHostApi::RegisterUiModule(*this) &&
         LuaHostApi::RegisterGitModule(*this) &&
         LuaHostApi::RegisterGitHubModule(*this) &&
         LuaHostApi::RegisterPanelModule(*this) &&
         LuaHostApi::RegisterWorkspaceModule(*this) &&
         LuaHostApi::RegisterWindowModule(*this) &&
         LuaHostApi::RegisterDiagnosticsModule(*this) &&
         LuaHostApi::RegisterStorageModule(*this) &&
         LuaHostApi::RegisterConfigModule(*this) &&
         LuaHostApi::RegisterTasksModule(*this) &&
         LuaHostApi::RegisterAsyncModule(*this) &&
         LuaHostApi::RegisterDecorationsModule(*this) &&
         LuaHostApi::RegisterEventsModule(*this) &&
         LuaHostApi::RegisterSqliteModule(*this);
}

bool LuaRunner::LoadScript(const std::string &file_name, const std::string &source)
{
  if (!L) {
    last_error = "Lua state not initialized";
    return false;
  }

  ArmDeadline();
  int top = lua_gettop(L);
  int rc = luaL_loadbuffer(L, source.data(), source.size(), file_name.c_str());
  if (rc != LUA_OK) {
    const char *err = lua_tostring(L, -1);
    last_error = err ? err : "luaL_loadbuffer error";
    lua_pop(L, 1);
    return false;
  }

  rc = lua_pcall(L, 0, LUA_MULTRET, 0);
  if (rc != LUA_OK) {
    const char *err = lua_tostring(L, -1);
    last_error = err ? err : "runtime error";
    lua_pop(L, 1);
    return false;
  }

  // A table the script returns holds its exported functions.
  if (lua_gettop(L) > top && lua_istable(L, top + 1)) {
    lua_pushvalue(L, top + 1);
    lua_setfield(L, LUA_REGISTRYINDEX, "redactor_plugin_exports");
  }
  lua_settop(L, top);

  return true;
}

static bool FindFunction(lua_State *L, const std::string &fn_name)
{
  lua_getfield(L, LUA_REGISTRYINDEX, "redactor_plugin_exports");
  if (lua_istable(L, -1)) {
    lua_getfield(L, -1, fn_name.c_str());
    if (lua_isfunction(L, -1)) {
      lua_remove(L, -2); // remove exports table, leave function on top
      return true;
    }
    lua_pop(L, 2); // pop non-function and exports table
  } else {
    lua_pop(L, 1); // pop non-table
  }

  lua_getglobal(L, fn_name.c_str());
  return lua_isfunction(L, -1);
}

bool LuaRunner::CallEntry(const std::string &fn_name)
{
  if (!L) {
    last_error = "Lua state not initialized";
    return false;
  }

  ArmDeadline();
  if (!FindFunction(L, fn_name)) {
    lua_pop(L, 1);
    last_error = "function not found: " + fn_name;
    return false;
  }

  int rc = lua_pcall(L, 0, 0, 0);
  if (rc != LUA_OK) {
    const char *err = lua_tostring(L, -1);
    last_error = err ? err : "runtime error";
    lua_pop(L, 1);
    return false;
  }

  return true;
}

bool LuaRunner::CallEntryWithStrArgs(const std::string &fn_name, const std::vector<std::string> &args)
{
  if (!L) {
    last_error = "Lua state not initialized";
    return false;
  }

  ArmDeadline();
  if (!FindFunction(L, fn_name)) {
    lua_pop(L, 1);
    last_error = "function not found: " + fn_name;
    return false;
  }

  for (const auto &arg : args) {
    lua_pushlstring(L, arg.data(), arg.size());
  }

  int rc = lua_pcall(L, (int)args.size(), 0, 0);
  if (rc != LUA_OK) {
    const char *err = lua_tostring(L, -1);
    last_error = err ? err : "runtime error";
    lua_pop(L, 1);
    return false;
  }

  return true;
}

bool LuaRunner::HasEntry(const std::string &fn_name) const
{
  if (!L) return false;
  int top = lua_gettop(L);
  bool found = FindFunction(L, fn_name);
  lua_settop(L, top);
  return found;
}

bool LuaRunner::CallGitResult(const std::string &kind, int req_id, const std::string &payload)
{
  if (!L) {
    last_error = "Lua state not initialized";
    return false;
  }

  ArmDeadline();
  if (!FindFunction(L, "onGitResult")) {
    lua_pop(L, 1);
    last_error = "function not found: onGitResult";
    return false;
  }

  lua_pushlstring(L, kind.data(), kind.size());
  lua_pushinteger(L, req_id);
  lua_pushlstring(L, payload.data(), payload.size());

  int rc = lua_pcall(L, 3, 0, 0);
  if (rc != LUA_OK) {
    const char *err = lua_tostring(L, -1);
    last_error = err ? err : "runtime error";
    lua_pop(L, 1);
    return false;
  }

  return true;
}

bool LuaRunner::CallGithubResult(const std::string &kind, int req_id, const std::string &payload)
{
  if (!L) {
    last_error = "Lua state not initialized";
    return false;
  }

  ArmDeadline();
  if (!FindFunction(L, "onGithubResult")) {
    lua_pop(L, 1);
    last_error = "function not found: onGithubResult";
    return false;
  }

  lua_pushlstring(L, kind.data(), kind.size());
  lua_pushinteger(L, req_id);
  lua_pushlstring(L, payload.data(), payload.size());

  int rc = lua_pcall(L, 3, 0, 0);
  if (rc != LUA_OK) {
    const char *err = lua_tostring(L, -1);
    last_error = err ? err : "runtime error";
    lua_pop(L, 1);
    return false;
  }

  return true;
}

bool LuaRunner::CallTaskResult(int task_id, int exit_code, const std::string &output, int lua_cb_ref)
{
  if (!L) {
    last_error = "Lua state not initialized";
    return false;
  }

  // 1. If a specific callback was registered, invoke it
  if (lua_cb_ref != -1 && lua_cb_ref != LUA_NOREF) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_cb_ref);
    luaL_unref(L, LUA_REGISTRYINDEX, lua_cb_ref);
    if (lua_isfunction(L, -1)) {
      ArmDeadline();
      lua_pushinteger(L, exit_code);
      lua_pushlstring(L, output.data(), output.size());
      if (lua_pcall(L, 2, 0, 0) != LUA_OK) {
        const char *err = lua_tostring(L, -1);
        last_error = err ? err : "runtime error in task callback";
        lua_pop(L, 1);
      }
    } else {
      lua_pop(L, 1);
    }
  }

  // 2. If the plugin defines onTaskResult(taskId, exitCode, output), call it
  if (HasEntry("onTaskResult")) {
    ArmDeadline();
    if (FindFunction(L, "onTaskResult")) {
      lua_pushinteger(L, task_id);
      lua_pushinteger(L, exit_code);
      lua_pushlstring(L, output.data(), output.size());

      int rc = lua_pcall(L, 3, 0, 0);
      if (rc != LUA_OK) {
        const char *err = lua_tostring(L, -1);
        last_error = err ? err : "runtime error";
        lua_pop(L, 1);
        return false;
      }
    } else {
      lua_pop(L, 1);
    }
  }

  return true;
}

void LuaRunner::ClearGlobal(const std::string &name)
{
  if (!L) return;
  lua_pushnil(L);
  lua_setglobal(L, name.c_str());
}

bool LuaRunner::CallKeyEvent(const std::string &key)
{
  if (!L) return false;
  ArmDeadline();
  bool ok = true;
  // A listener may add listeners: iterate over a copy.
  auto callbacks = event_callbacks;
  for (const auto &cb : callbacks) {
    if (cb.kind != KEY_EVENT_KIND || cb.lua_ref == -1) continue;
    lua_rawgeti(L, LUA_REGISTRYINDEX, cb.lua_ref);
    lua_pushlstring(L, key.data(), key.size());
    if (lua_pcall(L, 1, 0, 0) != LUA_OK) {
      const char *err = lua_tostring(L, -1);
      last_error = err ? err : "error in key listener";
      lua_pop(L, 1);
      ok = false;
    }
  }
  return ok;
}

bool LuaRunner::CallDocumentEvent(int kind, const std::string &path)
{
  if (!L) return false;
  ArmDeadline();

  // 1. Invoke registered listener callbacks from redactor.events
  for (const auto &cb : event_callbacks) {
    if (cb.kind == kind && cb.lua_ref != -1) {
      lua_rawgeti(L, LUA_REGISTRYINDEX, cb.lua_ref);
      if (lua_isfunction(L, -1)) {
        lua_pushlstring(L, path.data(), path.size());
        if (lua_pcall(L, 1, 0, 0) != LUA_OK) {
          const char *err = lua_tostring(L, -1);
          last_error = err ? err : "error in event listener";
          lua_pop(L, 1);
        }
      } else {
        lua_pop(L, 1);
      }
    }
  }

  // 2. Invoke exported functions
  const char *fn_names[4] = {nullptr, nullptr, nullptr, nullptr};
  switch (kind) {
    case 1: // DID_OPEN
      fn_names[0] = "onDidOpenTextDocument";
      fn_names[1] = "on_did_open_text_document";
      fn_names[2] = "onDidOpen";
      fn_names[3] = "on_did_open";
      break;
    case 2: // DID_CHANGE
      fn_names[0] = "onDidChangeTextDocument";
      fn_names[1] = "on_did_change_text_document";
      fn_names[2] = "onDidChange";
      fn_names[3] = "on_did_change";
      break;
    case 3: // DID_SAVE
      fn_names[0] = "onDidSaveTextDocument";
      fn_names[1] = "on_did_save_text_document";
      fn_names[2] = "onDidSave";
      fn_names[3] = "on_did_save";
      break;
    case 4: // DID_CHANGE_ACTIVE
      fn_names[0] = "onDidChangeActiveEditor";
      fn_names[1] = "on_did_change_active_editor";
      fn_names[2] = "onDidChangeActive";
      fn_names[3] = "on_did_change_active";
      break;
  }

  for (int i = 0; i < 4; ++i) {
    if (fn_names[i] && HasEntry(fn_names[i])) {
      CallEntryWithStrArgs(fn_names[i], {path});
      break;
    }
  }

  return true;
}
