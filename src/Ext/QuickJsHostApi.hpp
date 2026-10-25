#pragma once

// The host modules a JavaScript plugin sees: redactor.commands and
// redactor.editor, mirroring the Lua modules in LuaHostApi.cpp. Called through
// QuickJsRunner::RegisterHostModules.

struct JSContext;

namespace QuickJsHostApi {

// Adds the global `redactor` object with its `commands` and `editor` members.
bool InstallModules(JSContext *ctx);

} // namespace QuickJsHostApi
