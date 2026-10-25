#pragma once
#include "LuaRunner.hpp"
#include "UmkaHostApi.hpp"
#include <functional>
#include <string>

struct RedactorWindow;
struct DeclarativeWidget;

namespace LuaHostApi {

void SetActiveRunner(WeakRef<LuaRunner> runner);
WeakRef<LuaRunner> GetActiveRunner();

void SetShowModalFn(std::function<void(RedactorWindow *, DeclarativeWidget, WeakRef<LuaRunner>, std::string)> show_modal);
void SetShowQuickPickFn(std::function<void(RedactorWindow *, std::vector<UmkaHostApi::QuickPickItem>, std::string, WeakRef<LuaRunner>, std::string)> show_quick_pick);

// What the three setters above bind, swapped per call like UmkaHostApi::CallState.
struct CallState
{
  WeakRef<LuaRunner> active_runner;
  std::function<void(RedactorWindow *, DeclarativeWidget, WeakRef<LuaRunner>, std::string)> show_modal_fn;
  std::function<void(RedactorWindow *, std::vector<UmkaHostApi::QuickPickItem>, std::string, WeakRef<LuaRunner>, std::string)> show_quick_pick_fn;
};
CallState SwapCallState(CallState next);

bool RegisterCommandsModule(LuaRunner &runner);
bool RegisterEditorModule(LuaRunner &runner);
bool RegisterUiModule(LuaRunner &runner);
bool RegisterGitModule(LuaRunner &runner);
bool RegisterGitHubModule(LuaRunner &runner);
bool RegisterPanelModule(LuaRunner &runner);
bool RegisterWorkspaceModule(LuaRunner &runner);
bool RegisterWindowModule(LuaRunner &runner);
bool RegisterDiagnosticsModule(LuaRunner &runner);
bool RegisterStorageModule(LuaRunner &runner);
bool RegisterConfigModule(LuaRunner &runner);
bool RegisterTasksModule(LuaRunner &runner);
bool RegisterAsyncModule(LuaRunner &runner);
bool RegisterDecorationsModule(LuaRunner &runner);
bool RegisterEventsModule(LuaRunner &runner);
bool RegisterSqliteModule(LuaRunner &runner);

} // namespace LuaHostApi
