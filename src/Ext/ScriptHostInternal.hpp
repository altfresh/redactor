#pragma once
#include "ScriptHost.hpp"
#include <functional>
#include <string>

// State that ScriptHost.cpp owns and the Umka module bindings (UmkaHostApi.cpp) also read
// and write. Not part of the public ScriptHost API: only those two files include this.
namespace ScriptHost::Internal {

// What the host functions work on during a call (see ScriptHost::CallState).
extern CallState g_call;

// Set by ScriptHost::SetOpenDiffFn and friends, called by ui.openDiff.
extern std::function<void(RedactorWindow *, std::string, std::string)> g_open_diff_fn;

// workspace.um's course folders and openFolder (see ScriptHost::SetCourseDirs).
extern std::string g_course_bundled_dir, g_course_install_dir;
extern std::function<void(RedactorWindow *, const std::string &)> g_open_folder_fn;

// The editor's cursor, read fresh each time rather than once per command, so a script that
// mutates the buffer and then reads the cursor sees the post-edit position.
inline BufferCurs CursorA() { return g_call.get_cursor_a ? g_call.get_cursor_a() : BufferCurs{}; }
inline BufferCurs CursorB() { return g_call.get_cursor_b ? g_call.get_cursor_b() : BufferCurs{}; }

} // namespace ScriptHost::Internal

namespace ScriptHost {
// ui.setRoot: makes the widget with this handle the root of the panel being rendered.
bool SetRootOfCurrentPanel(int handle);
} // namespace ScriptHost
