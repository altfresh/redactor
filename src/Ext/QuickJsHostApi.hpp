#pragma once

// The host modules a JavaScript plugin sees: redactor.commands,
// redactor.editor, and the payload parsers of redactor.git and redactor.github,
// mirroring the Lua modules in LuaHostApi.cpp. Called through
// QuickJsRunner::RegisterHostModules.

struct JSContext;

namespace QuickJsHostApi {

// Adds the global `redactor` object with its `commands`, `editor`, `git` and
// `github` members.
bool InstallModules(JSContext *ctx);

} // namespace QuickJsHostApi
