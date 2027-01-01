#pragma once
#include "RedactorWindow.hpp"

struct RedactorApp;
struct CommandContext;

inline bool _EditorHasKeys(const CommandContext &ctx)
{
  return ctx.window && ctx.window->EditorHasKeys() && !ctx.Editor()->IsTableShown() && !ctx.Editor()->IsHex() && !ctx.Editor()->Web() && !ctx.window->PaneTerminal();
}

#include "AgentFeature.hpp"
#include "WebTabs.hpp"

void RegisterBuiltinCommands(RedactorApp &app);
void RegisterWorkbenchCommands(RedactorApp &app);
void RegisterLayoutCommands(RedactorApp &app);
void RegisterGitCommands(RedactorApp &app);
void RegisterEditorCommands(RedactorApp &app);
void RegisterSpellcheckCommands(RedactorApp &app);
void RegisterAiCommands(RedactorApp &app);
void RegisterDapCommands(RedactorApp &app);
void RegisterRoadmapCommands(RedactorApp &app);
void RegisterSqliteCommands(RedactorApp &app);
void RegisterWindowCommands(RedactorApp &app);
