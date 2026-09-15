#pragma once
#include "UmkaRunner.hpp"

// Host API exposed to real Umka plugin scripts. Each Register* function
// declares an external module (a set of body-less `fn name*(...)`
// signatures a script can `import`) and binds its C++ implementation via
// UmkaRunner::AddFunc. Call these once per UmkaRunner, after Init() and
// before Compile().
namespace UmkaHostApi {

// "commands.um": logging and user-facing notifications.
//   import "commands.um"
//   commands::logMessage("hello")
//   commands::notifyInfo("Title", "message")
bool RegisterCommandsModule(UmkaRunner &runner);

} // namespace UmkaHostApi
