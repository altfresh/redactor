#pragma once
#include "UmkaRunner.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/Decoration.hpp"
#include "UI/DeclarativeUi.hpp"
#include <functional>
#include "Basics/RefCnt.hpp"
#include "LSP/LspClient.hpp"
#include <vector>

struct RedactorWindow;
struct DeclarativeWidget;
struct GithubHost;
struct GitHost;
struct LuaRunner;
struct TaskHost;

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
// The project folder the active window belongs to, for storage.um. Set once by
// the app; left unset (the default) storage.um refuses everything.
void SetProjectRootFn(std::function<std::string(RedactorWindow *)> root_of);

// workspace.um's installCourse and openFolder. A course is a folder the editor
// ships (the "courses" folder of its resources); installing copies it, once, to
// the user's course folder. The defaults ("" here) are courses/ in the resource
// root and ~/redactor-courses; tests point both somewhere else.
void SetCourseDirs(std::string bundled_dir, std::string install_dir);
// Makes the folder the project of the window; set by the app. Unset, openFolder refuses.
void SetOpenFolderFn(std::function<void(RedactorWindow *, const std::string &)> open_folder);

bool StorageHasKey(const std::string &plugin_name, bool has_permission, const std::string &key, RedactorWindow *win);
std::string StorageReadText(const std::string &plugin_name, bool has_permission, const std::string &key, RedactorWindow *win);
bool StorageWriteText(const std::string &plugin_name, bool has_permission, const std::string &key, const std::string &text, RedactorWindow *win);
bool StorageDeleteKey(const std::string &plugin_name, bool has_permission, const std::string &key, RedactorWindow *win);
std::vector<std::string> StorageListKeys(const std::string &plugin_name, bool has_permission, RedactorWindow *win);

// "config.um": query and update extension settings declared in plugin.toml
// [[configuration]]. Changes trigger the optional exported callback
// `fn onConfigChanged*(key: str, value: str)`.
bool RegisterConfigModule(UmkaRunner &runner);

bool ConfigSet(const std::string &plugin_name, const std::string &key, const std::string &value, RedactorWindow *win);
std::string ConfigGet(const std::string &plugin_name, const std::string &key, const std::string &default_val, RedactorWindow *win);
bool ConfigHas(const std::string &plugin_name, const std::string &key, RedactorWindow *win);
void SetManifestConfigDefault(const std::string &plugin_name, const std::string &key, const std::string &val);
std::string GetManifestConfigDefault(const std::string &plugin_name, const std::string &key);
void SetManifestConfigType(const std::string &plugin_name, const std::string &key, const std::string &type);
std::string GetManifestConfigType(const std::string &plugin_name, const std::string &key);
void ClearConfigCache();
void RegisterUmkaRunner(const std::string &plugin_name, WeakRef<UmkaRunner> runner);
void RegisterLuaRunner(const std::string &plugin_name, WeakRef<LuaRunner> runner);
RefCnt<UmkaRunner> GetUmkaRunner(const std::string &plugin_name);
RefCnt<LuaRunner> GetLuaRunner(const std::string &plugin_name);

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
struct PanelEvent
{
  std::string panel; // "<plugin>/<panel id>", as ExtHost keys it
  std::string id;    // the clicked button's id
};
// The panel whose render function is running; setRoot and the click callbacks
// it builds use it. Set by ExtHost around each render call.
void SetCurrentPanel(const std::string &key);
// The root setRoot was given during the last render call, if it was given one.
// Returns false when nothing was set.
bool TakePanelRoot(DeclarativeWidget &out);
// Clicks since the last call, in the order they happened.
std::vector<PanelEvent> TakePanelEvents();
// Queues a panel event (e.g. on Enter key press in a text input)
void QueuePanelEvent(const std::string &panel, const std::string &id);
// Reads/writes the text of a declarative input by id in the active modal or panel
std::string GetDeclarativeInputText(const std::string &id);
bool SetDeclarativeInputText(const std::string &id, const std::string &text);
void SetPanelTextAccessors(
  std::function<std::string(const std::string &panel, const std::string &id)> get_text,
  std::function<bool(const std::string &panel, const std::string &id, const std::string &text)> set_text
);
void SetModalTextAccessors(
  std::function<std::string(RedactorWindow *, const std::string &)> get_text,
  std::function<bool(RedactorWindow *, const std::string &, const std::string &)> set_text
);
// What editor::openDiff does: shows a unified diff in the built-in diff viewer, in a tab named `title`.
// What panel.setRoot does for Lua: makes widget `handle` or `widget` the root of the panel being rendered.
bool SetPanelRoot(int handle);
bool SetPanelRootWidget(DeclarativeWidget widget);
// The Lua plugin running (its name), for finding its panels' inputs; "" for none.
void SetActiveLuaPlugin(const std::string &plugin);
void SetOpenDiffFn(std::function<void(RedactorWindow *, std::string title, std::string patch)> fn);
// The host github.um talks to; null (the default) means none: available() is false.
void SetGithubHost(GithubHost *host);
GithubHost *GetGithubHost();
// The host git.um talks to; null (the default) means none: available() is false.
void SetGitHost(GitHost *host);
GitHost *GetGitHost();
// The host tasks.um talks to; null means none.
void SetTaskHost(TaskHost *host);
TaskHost *GetTaskHost();


// Every host module a plugin can import (commands, editor, ui): what a plugin's
// runner gets, so a new module is added in one place. Call it once per
// UmkaRunner, after Init() and before Compile().
bool RegisterAllHostModules(UmkaRunner &runner);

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
    std::function<void(std::vector<BufferEdit>)> apply_edits,
    std::function<std::string()> get_file_path = {},
    std::function<std::string()> get_language = {},
    std::function<bool()> is_dirty = {},
    std::function<bool()> save = {},
    std::function<void(BufferCurs, BufferCurs)> set_selection = {});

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

struct StatusBarItem {
  std::string id;
  std::string text;
  std::string command_id; // optional
};

bool SetStatusBarItem(const std::string &id, const std::string &text, const std::string &command_id = "");
std::string GetStatusBarItem(const std::string &id);
bool RemoveStatusBarItem(const std::string &id);
std::vector<StatusBarItem> GetStatusBarItems();
void ClearStatusBarItems();

int GetWindowWidth();
int GetWindowHeight();
bool IsWindowFocused();

bool ShowActionPrompt(const std::string &title, const std::string &message, const std::vector<std::string> &actions, const std::string &on_result);

struct QuickPickItem {
  std::string id;
  std::string label;
  std::string description;
};

bool ShowQuickPick(const std::vector<QuickPickItem> &items, const std::string &placeholder, const std::string &on_result);

// "diagnostics.um": publish and manage diagnostics (errors, warnings, info, hints)
// from linters and static analyzers.
//   import "diagnostics.um"
//   diags := []diagnostics::Diagnostic{
//     {startLine: 10, startCol: 0, endLine: 10, endCol: 5, message: "Type mismatch", severity: diagnostics::DiagnosticSeverity.ERROR}
//   }
//   diagnostics::set("src/main.cpp", "my_linter", diags)
bool RegisterDiagnosticsModule(UmkaRunner &runner);

bool SetDiagnostics(const std::string &file_path, const std::string &collection_id, const std::vector<LspDiagnostic> &diags);
bool ClearDiagnostics(const std::string &file_path, const std::string &collection_id = "");
bool ClearAllDiagnostics();
std::vector<LspDiagnostic> GetDiagnostics(const std::string &file_path, const std::string &collection_id = "");
void SetDiagnosticsChangedFn(std::function<void(const std::string &file_path)> fn);

// "decorations.um": publish and manage editor decorations (line backgrounds, gutter icons, virtual text, inlay hints)
bool RegisterDecorationsModule(UmkaRunner &runner);

bool SetDecorations(const std::string &file_path, const std::string &collection_id, const std::vector<Decoration> &decs);
bool AddDecoration(const std::string &file_path, const std::string &collection_id, const Decoration &dec);
bool ClearDecorations(const std::string &file_path, const std::string &collection_id = "");
bool ClearAllDecorations(const std::string &collection_id = "");
std::vector<Decoration> GetDecorations(const std::string &file_path, const std::string &collection_id = "");
void SetDecorationsChangedFn(std::function<void(const std::string &file_path)> fn);

// "events.um": Document lifecycle events (didOpen, didChange, didSave, didChangeActive)
enum class DocumentEventKind : uint8_t {
  DID_OPEN = 1,
  DID_CHANGE = 2,
  DID_SAVE = 3,
  DID_CHANGE_ACTIVE = 4
};

struct DocumentEvent {
  DocumentEventKind kind = DocumentEventKind::DID_OPEN;
  std::string path;
};

bool RegisterEventsModule(UmkaRunner &runner);
void DispatchDocumentEvent(DocumentEventKind kind, const std::string &path);
// How many document events have been dispatched: a panel that shows document
// text re-renders when this changes.
uint64_t DocumentEventCount();
// Key-down for events.on_key listeners (Lua only). `key` is e.g. "ctrl+shift+p".
void DispatchKeyEvent(const std::string &key);
DocumentEvent GetLastDocumentEvent();
void ClearLastDocumentEvent();

// "sqlite.um": embedded SQLite queries, schema inspection, and statement execution.
// Needs `permissions = ["sqlite"]` or `["database"]` in manifest.
bool RegisterSqliteModule(UmkaRunner &runner);
const char *SqliteModuleSource();

void SetOpenTableFn(std::function<bool(RedactorWindow *, std::string, std::string)> fn);
bool RequestOpenTable(const std::string &title, const std::string &csv);

// Sets the window ui::showModal/closeModal act on for the duration of
// the current plugin command call, and how to actually display/dismiss
// a modal there — both real operations, injected the same way
// ExtHost::get_active_editor is (see Extension.cpp) so this file
// doesn't need to know about RedactorWindow's real (SDL-heavy,
// test-target-excluded) definition. `runner` is who the modal's result
// (if any) gets dispatched back to — see SetActiveRunner.
//
// Also clears the widget arena ui::newXxx() handles index into, so
// handles don't leak across command invocations — a handle is only
// valid for the command call that created it.
void SetActiveWindow(RedactorWindow *window,
    std::function<void(RedactorWindow *, DeclarativeWidget, WeakRef<UmkaRunner>, std::string)> show_modal,
    std::function<void(RedactorWindow *)> close_modal,
    std::function<void(RedactorWindow *, std::string)> open_file,
    std::function<void(RedactorWindow *, std::string)> new_buffer,
    std::function<double(RedactorWindow *, std::string)> get_zoom = nullptr,
    std::function<bool(RedactorWindow *, std::string, double)> set_zoom = nullptr,
    std::function<std::string(RedactorWindow *)> get_project_root = nullptr,
    std::function<std::vector<std::string>(RedactorWindow *)> get_open_files = nullptr,
    std::function<std::vector<std::string>(RedactorWindow *, std::string)> find_files = nullptr,
    std::function<int(RedactorWindow *)> get_width = nullptr,
    std::function<int(RedactorWindow *)> get_height = nullptr,
    std::function<bool(RedactorWindow *)> is_focused = nullptr,
    std::function<void(RedactorWindow *, std::vector<QuickPickItem>, std::string, WeakRef<UmkaRunner>, std::string)> show_quick_pick = nullptr,
    std::function<void(RedactorWindow *, DeclarativeWidget, std::string plugin, std::string on_result)> show_wasm_modal = nullptr);

// Shows a modal for a WASM plugin (see WasmRunner's ui_show_modal). The result
// goes to the plugin's `on_result` export, by plugin name. False with no window.
bool ShowWasmModal(const std::string &plugin, const DeclarativeWidget &widget, const std::string &on_result);

// The runner ui::showModal hands to SetActiveWindow's show_modal
// callback as the target for the result dispatch. Set by ExtHost around
// each CallEntry (see Extension.cpp) — separate from SetActiveWindow
// because the specific UmkaRunner isn't known at the outer,
// CommandContext-level call site, only inside ExecuteCommand's bound
// closure.
void SetActiveRunner(WeakRef<UmkaRunner> runner);

// Everything SetActiveEditor, SetActiveWindow, SetActiveRunner, SetCurrentPanel
// and SetActiveLuaPlugin bind: what one call into a plugin works on. ExtHost
// swaps a fresh one in for each call and the previous one back after it (see
// ExtHost::CallScope), so a call made from inside another (a modal's result
// handler run from a plugin command) leaves the outer one as it was.
struct CallState
{
  // The editor: null buffer means none (editor.* return empty values).
  Buffer *active_buffer = nullptr;
  std::function<BufferCurs()> get_cursor_a;
  std::function<BufferCurs()> get_cursor_b;
  std::function<void(std::vector<BufferEdit>)> apply_edits;
  std::function<std::string()> get_file_path;
  std::function<std::string()> get_language;
  std::function<bool()> is_dirty;
  std::function<bool()> save_editor;
  std::function<void(BufferCurs, BufferCurs)> set_selection;

  // The window and what the host does in it.
  RedactorWindow *active_window = nullptr;
  std::function<void(RedactorWindow *, DeclarativeWidget, WeakRef<UmkaRunner>, std::string)> show_modal_fn;
  std::function<void(RedactorWindow *)> close_modal_fn;
  std::function<void(RedactorWindow *, std::string)> open_file_fn;
  std::function<void(RedactorWindow *, std::string)> new_buffer_fn;
  std::function<bool(RedactorWindow *, std::string, std::string)> open_table_fn;
  std::function<double(RedactorWindow *, std::string)> get_zoom_fn;
  std::function<bool(RedactorWindow *, std::string, double)> set_zoom_fn;
  std::function<std::string(RedactorWindow *)> get_workspace_root_fn;
  std::function<std::vector<std::string>(RedactorWindow *)> get_open_files_fn;
  std::function<std::vector<std::string>(RedactorWindow *, std::string)> find_files_fn;
  std::function<int(RedactorWindow *)> get_window_width_fn;
  std::function<int(RedactorWindow *)> get_window_height_fn;
  std::function<bool(RedactorWindow *)> is_window_focused_fn;
  std::function<void(RedactorWindow *, std::vector<QuickPickItem>, std::string, WeakRef<UmkaRunner>, std::string)> show_quick_pick_fn;
  std::function<void(RedactorWindow *, DeclarativeWidget, std::string, std::string)> show_wasm_modal_fn;

  // Who is running, and the widgets it built (ui.* handles index into them).
  WeakRef<UmkaRunner> active_runner;
  std::string active_lua_plugin;
  std::vector<DeclarativeWidget> widget_arena;

  // The panel being rendered, and the root it gave panel.setRoot.
  std::string current_panel;
  bool have_panel_root = false;
  DeclarativeWidget panel_root;

  // The host the call came through: what git.um and github.um talk to, and
  // where panels keep their inputs' text. Null/empty: none.
  GithubHost *github = nullptr;
  GitHost *git = nullptr;
  TaskHost *tasks = nullptr;
  std::function<std::string(const std::string &panel, const std::string &id)> get_panel_text;
  std::function<bool(const std::string &panel, const std::string &id, const std::string &text)> set_panel_text;
};
// Makes `next` what the host functions see; returns what they saw before.
CallState SwapCallState(CallState next);

// Context accessors shared with other language runners (e.g., LuaRunner)
Buffer *GetActiveBuffer();
BufferCurs GetCursorA();
BufferCurs GetCursorB();
void ApplyEdits(std::vector<BufferEdit> edits);
std::string GetEditorFilePath();
std::string GetEditorLanguage();
bool GetEditorIsDirty();
bool SaveActiveEditor();
bool SetEditorSelection(BufferCurs a, BufferCurs b);

RedactorWindow *GetActiveWindow();
void CloseActiveModal();
void RequestOpenFile(const std::string &path);
void RequestNewBuffer(const std::string &content);
void RequestOpenDiff(const std::string &title, const std::string &patch);
double QueryZoom(const std::string &target);
bool ApplyZoom(const std::string &target, double factor);
std::string GetWorkspaceRoot();
std::string GetWorkspaceActiveFile();
std::vector<std::string> GetWorkspaceOpenFiles();
std::vector<std::string> FindWorkspaceFiles(const std::string &pattern);
int PushWidget(DeclarativeWidget widget);
bool ValidHandle(int handle);
DeclarativeWidget *GetWidget(int handle);

} // namespace UmkaHostApi
