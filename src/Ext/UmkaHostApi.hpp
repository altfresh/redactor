#pragma once
#include "UmkaRunner.hpp"
#include "TextEngine/Buffer.hpp"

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

// "editor.um": read-only access to the buffer that was focused when the
// command was invoked (text, cursor position, selection). See
// SetActiveBuffer — a script sees whatever buffer was active at call
// time, or empty/zero values if none was.
//   import "editor.um"
//   text := editor::getText()
bool RegisterEditorModule(UmkaRunner &runner);

// Sets the buffer editor.* host functions read from, for the duration of
// the current plugin command call — the caller (ExtHost, via the
// CommandContext-aware registration in Extension.cpp) is expected to
// call this immediately before invoking the command and clear it
// (buffer = nullptr) immediately after.
//
// This is a single shared pointer rather than per-call context threaded
// through Umka's C API (upvalues/closures are keyed to a fixed pointer
// at registration time, not per-call) — safe because plugin commands run
// synchronously on the main thread and never concurrently.
void SetActiveBuffer(Buffer *buffer, BufferCurs cursor_a, BufferCurs cursor_b);

} // namespace UmkaHostApi
