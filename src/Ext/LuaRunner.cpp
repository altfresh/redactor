#include "LuaRunner.hpp"
#include "LuaHostApi.hpp"
extern "C" {
#include "lua.h"
#include "lualib.h"
#include "lauxlib.h"
}

LuaRunner::~LuaRunner()
{
  if (L) {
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

  // Open standard Lua libraries
  luaL_openlibs(L);

  return true;
}

bool LuaRunner::RegisterHostModules()
{
  if (!L) return false;
  return LuaHostApi::RegisterCommandsModule(*this) &&
         LuaHostApi::RegisterEditorModule(*this) &&
         LuaHostApi::RegisterUiModule(*this);
}

bool LuaRunner::LoadScript(const std::string &file_name, const std::string &source)
{
  if (!L) {
    last_error = "Lua state not initialized";
    return false;
  }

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

  // If the top-level script returned a table of exports, store it in the registry
  if (lua_gettop(L) > 0 && lua_istable(L, -1)) {
    lua_setfield(L, LUA_REGISTRYINDEX, "redactor_plugin_exports");
  } else if (lua_gettop(L) > 0) {
    lua_pop(L, lua_gettop(L));
  }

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
