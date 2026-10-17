#pragma once
#include "LuaRunner.hpp"
#include <functional>
#include <string>

struct RedactorWindow;
struct DeclarativeWidget;

namespace LuaHostApi {

void SetActiveRunner(WeakRef<LuaRunner> runner);
WeakRef<LuaRunner> GetActiveRunner();

void SetShowModalFn(std::function<void(RedactorWindow *, DeclarativeWidget, WeakRef<LuaRunner>, std::string)> show_modal);

bool RegisterCommandsModule(LuaRunner &runner);
bool RegisterEditorModule(LuaRunner &runner);
bool RegisterUiModule(LuaRunner &runner);
bool RegisterGitModule(LuaRunner &runner);
bool RegisterPanelModule(LuaRunner &runner);
bool RegisterWorkspaceModule(LuaRunner &runner);
bool RegisterWindowModule(LuaRunner &runner);

} // namespace LuaHostApi
