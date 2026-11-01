#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RegisterWorkbenchCommands.cpp"
#include "RegisterLayoutCommands.cpp"
#include "RegisterGitCommands.cpp"
#include "RegisterEditorCommands.cpp"
#include "RegisterSpellcheckCommands.cpp"
#include "RegisterAiCommands.cpp"
#include "RegisterDapCommands.cpp"
#include "RegisterSqliteCommands.cpp"
#include "RegisterRoadmapCommands.cpp"
#include "RegisterWindowCommands.cpp"
#include "Print.hpp"

void RegisterBuiltinCommands(RedactorApp &app)
{
  // First: its shortcuts only apply in web tabs and pass on everywhere else.
  RegisterWebCommands(app);
  RegisterWorkbenchCommands(app);
  RegisterLayoutCommands(app);
  RegisterGitCommands(app);
  RegisterEditorCommands(app);
  RegisterSpellcheckCommands(app);
  RegisterAgentCommands(app);
  RegisterAiCommands(app);
  RegisterDapCommands(app);
  RegisterSqliteCommands(app);
  RegisterRoadmapCommands(app);
  RegisterPrintCommands(app);
}
