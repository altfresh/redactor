#pragma once
#include "ScriptHost.hpp"
#include "UmkaRunner.hpp"

// Host API exposed to real Umka plugin scripts. Each Register* function
// declares an external module (a set of body-less `fn name*(...)`
// signatures a script can `import`) and binds its C++ implementation via
// UmkaRunner::AddFunc. Call these once per UmkaRunner, after Init() and
// before Compile(). The state the bound functions work on is ScriptHost's.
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

// "github.um": read the project's open pull requests, or ask for the commands
// that would merge a stack, through `gh`. The script names no program or
// argument; the host builds every command (see GithubHost.hpp). Needs
// `permissions = ["github"]` in the manifest and the user's consent.
//   import "github.um"
//   if github::permitted() { github::listPulls(1) }
//   fn onGithubResult*(kind: str, reqId: int, payload: str) { ... }
bool RegisterGithubModule(UmkaRunner &runner);

// The module's declarations, as the script sees them.
const char *GithubModuleSource();

// "git.um": inspect and control the project's git repository.
// Needs `permissions = ["git"]` in the manifest and the user's consent.
//   import "git.um"
//   if git::permitted() { git::getStatus(1) }
//   fn onGitResult*(kind: str, reqId: int, payload: str) { ... }
bool RegisterGitModule(UmkaRunner &runner);

const char *GitModuleSource();

// "storage.um": a plugin's own small text files, under
// <project>/.redactor/plugins/<plugin>/<key>.txt. Needs `permissions = ["storage"]`
// in the manifest. Keys are [A-Za-z0-9_-], 1 to 64 characters; anything else is
// refused, so a script never names a path.
//   import "storage.um"
//   text := storage::readText("board")
//   ok := storage::writeText("board", text)
bool RegisterStorageModule(UmkaRunner &runner);

// "config.um": query and update extension settings declared in plugin.toml
// [[configuration]]. Changes trigger the optional exported callback
// `fn onConfigChanged*(key: str, value: str)`.
bool RegisterConfigModule(UmkaRunner &runner);

// "tasks.um": spawn and manage background commands/processes without blocking UI.
//   import "tasks.um"
//   id := tasks::spawn("cargo", ["check"], "")
//   fn onTaskResult*(taskId: int, exitCode: int, output: str)
bool RegisterTasksModule(UmkaRunner &runner);

// "json.um": read a JSON text by path ("a.b[2].c"). Always available; nothing is kept
// between calls (parse once yourself and keep what you need).
//   import "json.um"
//   n := json::getLen(text, "items")          // -1 if not an array or object
//   name := json::getStr(text, "items[0].name")
bool RegisterJsonModule(UmkaRunner &runner);

// "regex.um": test a pattern (JavaScript syntax, ^ and $ at each line's edge)
// against a text. Always available. A pattern that doesn't compile matches nothing.
//   import "regex.um"
//   ok := regex::test("to\\s*:\\s*4", output, false)
bool RegisterRegexModule(UmkaRunner &runner);

// "panel.um": the body of a sidebar panel the plugin declared in its manifest.
// The panel's `render` function calls setRoot with a widget built through
// ui.um; a button's click comes back to the plugin's
// `fn onPanelEvent*(panel: str, id: str)`. Only buttons are interactive;
// text input is display-only, as in ui.um.
//   import "panel.um"
//   fn renderBoard*(panel: str) { panel::setRoot(root) }
bool RegisterPanelModule(UmkaRunner &runner);

// Every host module a plugin can import (commands, editor, ui): what a plugin's
// runner gets, so a new module is added in one place. Call it once per
// UmkaRunner, after Init() and before Compile().
bool RegisterAllHostModules(UmkaRunner &runner);

// "ui.um": build a small widget tree (row/column/text/button/...) and
// show it as a modal dialog. Widgets are built via a handle-based
// builder API (each newXxx() call returns an int handle; addChild
// attaches one built widget to a container) rather than passed as a
// tree literal, since Umka has no convenient way to hand a recursive
// struct built by the host back to itself — see doc/UMKA_PLUGIN_API.md
// for a worked example.
//
//   import "ui.um"
//   modal := ui::newModal("confirm")
//   ui::addChild(modal, ui::newText("Delete this file?"))
//   ui::addChild(modal, ui::newButton("yes", "Delete"))
//   ui::addChild(modal, ui::newButton("no", "Cancel"))
//   ui::showModal(modal, "onConfirmResult")
//
// When the user clicks a button, the modal closes and the plugin's
// exported `fn onConfirmResult*(widgetId: str, label: str)` is called
// with the clicked button's id and label — see UmkaRunner::
// CallEntryWithStrArgs. There is currently no way to keep a modal open
// across a click (e.g. for a live-updating form); call showModal again
// from the result handler to present a follow-up dialog instead.
bool RegisterUiModule(UmkaRunner &runner);

bool RegisterWorkspaceModule(UmkaRunner &runner);

// "window.um": custom status bar items, window dimensions/focus, and action prompts.
//   import "window.um"
//   window::setStatusBarItem("my_item", "Hello Status")
//   window::setStatusBarButton("my_btn", "Click Me", "command.id")
//   w := window::getWidth()
//   h := window::getHeight()
//   f := window::isFocused()
//   window::showActionPrompt("Confirm", "Proceed?", ["Yes", "No"], "onPromptResult")
bool RegisterWindowModule(UmkaRunner &runner);

// "diagnostics.um": publish and manage diagnostics (errors, warnings, info, hints)
// from linters and static analyzers.
//   import "diagnostics.um"
//   diags := []diagnostics::Diagnostic{
//     {startLine: 10, startCol: 0, endLine: 10, endCol: 5, message: "Type mismatch", severity: diagnostics::DiagnosticSeverity.ERROR}
//   }
//   diagnostics::set("src/main.cpp", "my_linter", diags)
bool RegisterDiagnosticsModule(UmkaRunner &runner);

// "decorations.um": publish and manage editor decorations (line backgrounds, gutter icons, virtual text, inlay hints)
bool RegisterDecorationsModule(UmkaRunner &runner);

bool RegisterEventsModule(UmkaRunner &runner);

// "sqlite.um": embedded SQLite queries, schema inspection, and statement execution.
// Needs `permissions = ["sqlite"]` or `["database"]` in manifest.
bool RegisterSqliteModule(UmkaRunner &runner);

const char *SqliteModuleSource();

} // namespace UmkaHostApi
