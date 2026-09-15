#pragma once
#include "UmkaRunner.hpp"
#include "TextEngine/Buffer.hpp"
#include <functional>
#include <vector>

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

// "editor.um": access to the buffer that was focused when the command
// was invoked — text, cursor, selection (read), plus insert/remove
// (write, see BufferEdit/SetActiveEditor). A script sees whatever buffer
// was active at call time, or empty/zero/no-op values if none was.
//   import "editor.um"
//   text := editor::getText()
bool RegisterEditorModule(UmkaRunner &runner);

// One text edit: replace [from, to) with new_text. from == to is a pure
// insert; new_text == "" is a pure removal. Coordinates are clamped to
// the buffer by the same sanitization Buffer::Insert/Remove already do
// for any other edit source (LSP, user typing) — an out-of-range plugin
// call can't corrupt the buffer or crash, at worst it lands somewhere
// unintended.
struct BufferEdit {
  BufferCurs from;
  BufferCurs to;
  std::string new_text;
};

// Sets the editor context editor.* host functions read/write for the
// duration of the current plugin command call — the caller (ExtHost, via
// the CommandContext-aware registration in Extension.cpp) is expected to
// call this immediately before invoking the command and clear it
// (SetActiveEditor(nullptr, {}, {}, {})) immediately after.
//
// get_cursor_a/get_cursor_b are called fresh on every editor::getCursor*
// /hasSelection/getSelectionText call rather than snapshotted once, so a
// script that calls insert()/remove() and then reads the cursor sees the
// post-edit position (apply_edits, via Editor::ApplyTextEdits, moves the
// real cursor as a side effect).
//
// This is shared/global state rather than per-call context threaded
// through Umka's C API (upvalues/closures are keyed to a fixed pointer
// at registration time, not per-call) — safe because plugin commands run
// synchronously on the main thread and never concurrently.
void SetActiveEditor(Buffer *buffer,
    std::function<BufferCurs()> get_cursor_a,
    std::function<BufferCurs()> get_cursor_b,
    std::function<void(std::vector<BufferEdit>)> apply_edits);

} // namespace UmkaHostApi
