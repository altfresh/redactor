#include "UmkaHostApi.hpp"
#include "Notify.hpp"
#include "Doctor/Doctor.hpp"
#include "UI/DeclarativeUi.hpp"
#include "GithubHost.hpp"
#include "GitHost.hpp"
#include "TaskHost.hpp"
#include "SqliteHostApi.hpp"
#include "Basics/FS.hpp"
#include "Basics/Paths.hpp"
#include <algorithm>
#include <cctype>
#include <filesystem>

namespace {

// What the host functions work on during a call (see ScriptHost::CallState).
ScriptHost::CallState g_call;

const char *ParamStr(UmkaStackSlot *params, int index)
{
  const char *s = (const char *)umkaGetParam(params, index)->ptrVal;
  return s ? s : "";
}

void Umka_Log(UmkaStackSlot *params, UmkaStackSlot */*result*/)
{
  Doctor::LogInfo("[UmkaPlugin] %s", ParamStr(params, 0));
}

void Umka_NotifyInfo(UmkaStackSlot *params, UmkaStackSlot */*result*/)
{
  Doctor::LogInfo("[UmkaPlugin] %s: %s", ParamStr(params, 0), ParamStr(params, 1));
  ExtNotify::Send(ExtNotify::Level::INFO, ParamStr(params, 0), ParamStr(params, 1));
}

void Umka_NotifyWarning(UmkaStackSlot *params, UmkaStackSlot */*result*/)
{
  Doctor::LogWarning("[UmkaPlugin] %s: %s", ParamStr(params, 0), ParamStr(params, 1));
  ExtNotify::Send(ExtNotify::Level::WARN, ParamStr(params, 0), ParamStr(params, 1));
}

void Umka_NotifyError(UmkaStackSlot *params, UmkaStackSlot */*result*/)
{
  Doctor::LogError("[UmkaPlugin] %s: %s", ParamStr(params, 0), ParamStr(params, 1));
  ExtNotify::Send(ExtNotify::Level::FAILED, ParamStr(params, 0), ParamStr(params, 1));
}

// Set by ScriptHost::SetActiveEditor, read/called by the editor.*
// trampolines below. g_call.active_buffer == nullptr means no editor was
// active — every editor.* function degrades to an empty/zero/no-op
// result in that case rather than crashing, since a plugin command can
// run with no editor focused (or outside a window context, as in tests).

// Read fresh each time rather than once per command, so a script that
// mutates the buffer and then reads the cursor sees the post-edit
// position (apply_edits moves the real cursor as a side effect).
BufferCurs CursorA() { return g_call.get_cursor_a ? g_call.get_cursor_a() : BufferCurs{}; }
BufferCurs CursorB() { return g_call.get_cursor_b ? g_call.get_cursor_b() : BufferCurs{}; }

void Umka_GetText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::string text = g_call.active_buffer ? g_call.active_buffer->GetRange(g_call.active_buffer->GetWholeRange()) : "";
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, text.c_str());
}

void Umka_GetLineCount(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int count = g_call.active_buffer ? (int)g_call.active_buffer->lines.size() : 0;
  umkaGetResult(params, result)->intVal = count;
}

void Umka_GetLine(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  int line = (int)umkaGetParam(params, 0)->intVal;
  std::string text;
  if (g_call.active_buffer && line >= 0 && line < (int)g_call.active_buffer->lines.size())
    text = g_call.active_buffer->lines[line].data;
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, text.c_str());
}

void Umka_GetCursorLine(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = g_call.active_buffer ? CursorA().line : 0;
}

void Umka_GetCursorCol(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = g_call.active_buffer ? CursorA().column : 0;
}

void Umka_HasSelection(UmkaStackSlot *params, UmkaStackSlot *result)
{
  bool has = g_call.active_buffer && !Buffer::CursorsEqual(CursorA(), CursorB());
  umkaGetResult(params, result)->intVal = has ? 1 : 0;
}

void Umka_GetSelectionText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::string text;
  BufferCurs a = CursorA(), b = CursorB();
  if (g_call.active_buffer && !Buffer::CursorsEqual(a, b)) {
    text = g_call.active_buffer->GetRange({std::min(a, b), std::max(a, b)});
  }
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, text.c_str());
}

void Umka_InsertText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  bool ok = g_call.active_buffer && g_call.apply_edits;
  if (ok) {
    BufferCurs at{(int)umkaGetParam(params, 0)->intVal, (int)umkaGetParam(params, 1)->intVal};
    g_call.apply_edits({ScriptHost::BufferEdit{at, at, ParamStr(params, 2)}});
  }
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_Remove(UmkaStackSlot *params, UmkaStackSlot *result)
{
  bool ok = g_call.active_buffer && g_call.apply_edits;
  if (ok) {
    BufferCurs from{(int)umkaGetParam(params, 0)->intVal, (int)umkaGetParam(params, 1)->intVal};
    BufferCurs to{(int)umkaGetParam(params, 2)->intVal, (int)umkaGetParam(params, 3)->intVal};
    g_call.apply_edits({ScriptHost::BufferEdit{from, to, ""}});
  }
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_ReplaceSelection(UmkaStackSlot *params, UmkaStackSlot *result)
{
  BufferCurs a = CursorA(), b = CursorB();
  bool ok = g_call.active_buffer && g_call.apply_edits && !Buffer::CursorsEqual(a, b);
  if (ok) {
    g_call.apply_edits({ScriptHost::BufferEdit{std::min(a, b), std::max(a, b), ParamStr(params, 0)}});
  }
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GetFilePath(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::string path = ScriptHost::GetEditorFilePath();
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, path.c_str());
}

void Umka_GetLanguage(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::string lang = ScriptHost::GetEditorLanguage();
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, lang.c_str());
}

void Umka_IsDirty(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = ScriptHost::GetEditorIsDirty() ? 1 : 0;
}

void Umka_Save(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = ScriptHost::SaveActiveEditor() ? 1 : 0;
}

void Umka_SetCursor(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int line = (int)umkaGetParam(params, 0)->intVal;
  int col = (int)umkaGetParam(params, 1)->intVal;
  bool ok = ScriptHost::SetEditorSelection(BufferCurs{line, col}, BufferCurs{line, col});
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_SetSelection(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int from_line = (int)umkaGetParam(params, 0)->intVal;
  int from_col = (int)umkaGetParam(params, 1)->intVal;
  int to_line = (int)umkaGetParam(params, 2)->intVal;
  int to_col = (int)umkaGetParam(params, 3)->intVal;
  bool ok = ScriptHost::SetEditorSelection(BufferCurs{from_line, from_col}, BufferCurs{to_line, to_col});
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

// Set by ScriptHost::SetActiveWindow / SetActiveRunner, read/called by
// the ui.* trampolines below. Widgets built by ui::newXxx() live in
// g_call.widget_arena for the duration of one command invocation — handles
// are indices into it, and it's cleared each time SetActiveWindow is
// called (i.e. once per command), so a handle from a previous command
// is never valid in a later one.
std::function<void(RedactorWindow *, std::string, std::string)> g_open_diff_fn;
static std::vector<ScriptHost::StatusBarItem> g_status_bar_items;

void Umka_WorkspaceGetRoot(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::string root = ScriptHost::GetWorkspaceRoot();
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, root.c_str());
}

// A file under the project folder, as text: for a plugin that asked for the
// "files" permission, and only for a path inside the folder (relative, no
// "..", and not out through a symbolic link). "" if there is no such file,
// it is over 4 MB, or any of that is not so.
std::string ReadProjectText(std::string_view rel)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  if (!runner || !runner->Has(Capability::FILES)) return "";
  std::string root = ScriptHost::GetWorkspaceRoot();
  if (root.empty() || rel.empty()) return "";

  namespace fs = std::filesystem;
  fs::path relative = fs::path(std::string(rel)).lexically_normal();
  if (relative.empty() || relative.is_absolute() || relative.has_root_name()) return "";
  for (const fs::path &part : relative) {
    if (part == "..") return "";
  }
  fs::path full = fs::path(root) / relative;

  if (FS::IsBackendLocal()) {
    // A link inside the folder may still point out of it.
    std::error_code ec;
    fs::path real_root = fs::canonical(root, ec);
    if (ec) return "";
    fs::path real_full = fs::weakly_canonical(full, ec);
    if (ec) return "";
    fs::path inside = real_full.lexically_relative(real_root);
    if (inside.empty() || *inside.begin() == "..") return "";
    if (!fs::is_regular_file(real_full, ec)) return "";
  }
  std::optional<std::string> text = FS::ReadRawFileString(full.string());
  if (!text || text->size() > 4u * 1024 * 1024) return "";
  return *text;
}

std::string g_course_bundled_dir, g_course_install_dir;
std::function<void(RedactorWindow *, const std::string &)> g_open_folder_fn;

std::string CourseBundledDir()
{
  return g_course_bundled_dir.empty() ? Paths::Resource("courses") : g_course_bundled_dir;
}

std::string CourseInstallDir()
{
  if (!g_course_install_dir.empty()) return g_course_install_dir;
  const char *home = std::getenv("HOME");
  if (!home || !*home) home = std::getenv("USERPROFILE");
  return home && *home ? (std::filesystem::path(home) / "redactor-courses").string() : "";
}

// Copies the bundled course `name` to the user's course folder and returns
// where it is, or "" if it can't. A course that is already there is left as it
// is: it holds what the learner has done.
std::string InstallCourse(std::string_view name)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  if (!runner || !runner->Has(Capability::FILES) || !FS::IsBackendLocal()) return "";
  if (name.empty() || name.size() > 64) return "";
  for (char c : name) {
    if (!std::isalnum((unsigned char)c) && c != '_' && c != '-') return "";
  }

  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path from = fs::path(CourseBundledDir()) / std::string(name);
  std::string install = CourseInstallDir();
  if (install.empty() || !fs::is_directory(from, ec)) return "";
  fs::path to = fs::path(install) / std::string(name);

  if (fs::is_directory(to, ec) && !fs::is_empty(to, ec)) return to.string();
  fs::create_directories(to.parent_path(), ec);
  if (ec) return "";
  fs::copy(from, to, fs::copy_options::recursive, ec);
  if (ec) {
    fs::remove_all(to, ec);  // not half a course
    return "";
  }
  return to.string();
}

void Umka_WorkspaceInstallCourse(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::string path = InstallCourse(ParamStr(params, 0));
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, path.c_str());
}

void Umka_WorkspaceOpenFolder(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  std::string path = ParamStr(params, 0);
  bool ok = runner && runner->Has(Capability::FILES) && g_open_folder_fn && g_call.active_window &&
            !path.empty() && FS::IsDir(path);
  if (ok) g_open_folder_fn(g_call.active_window, path);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_WorkspaceReadText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::string text = ReadProjectText(ParamStr(params, 0));
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, text.c_str());
}

void Umka_WorkspaceGetActiveFile(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::string file = ScriptHost::GetWorkspaceActiveFile();
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, file.c_str());
}

void Umka_WorkspaceGetOpenFiles(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::vector<std::string> files = ScriptHost::GetWorkspaceOpenFiles();
  typedef UmkaDynArray(const char *) StrArray;
  StrArray *array = (StrArray *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *arrayType = umkaGetResultType(params, result);
  umkaMakeDynArray(umka, array, arrayType, (int)files.size());
  for (size_t i = 0; i < files.size(); ++i) {
    array->data[i] = umkaMakeStr(umka, files[i].c_str());
  }
}

void Umka_WorkspaceFindFiles(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  const char *pattern = ParamStr(params, 0);
  std::vector<std::string> files = ScriptHost::FindWorkspaceFiles(pattern ? pattern : "");
  typedef UmkaDynArray(const char *) StrArray;
  StrArray *array = (StrArray *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *arrayType = umkaGetResultType(params, result);
  umkaMakeDynArray(umka, array, arrayType, (int)files.size());
  for (size_t i = 0; i < files.size(); ++i) {
    array->data[i] = umkaMakeStr(umka, files[i].c_str());
  }
}

void Umka_WindowSetStatusBarItem(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *id = ParamStr(params, 0);
  const char *text = ParamStr(params, 1);
  bool ok = ScriptHost::SetStatusBarItem(id ? id : "", text ? text : "", "");
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_WindowSetStatusBarButton(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *id = ParamStr(params, 0);
  const char *text = ParamStr(params, 1);
  const char *cmd = ParamStr(params, 2);
  bool ok = ScriptHost::SetStatusBarItem(id ? id : "", text ? text : "", cmd ? cmd : "");
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_WindowGetStatusBarItem(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  const char *id = ParamStr(params, 0);
  std::string text = ScriptHost::GetStatusBarItem(id ? id : "");
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, text.c_str());
}

void Umka_WindowRemoveStatusBarItem(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *id = ParamStr(params, 0);
  bool ok = ScriptHost::RemoveStatusBarItem(id ? id : "");
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_WindowGetWidth(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = ScriptHost::GetWindowWidth();
}

void Umka_WindowGetHeight(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = ScriptHost::GetWindowHeight();
}

void Umka_WindowIsFocused(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = ScriptHost::IsWindowFocused() ? 1 : 0;
}

void Umka_WindowShowActionPrompt(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *title = ParamStr(params, 0);
  const char *msg = ParamStr(params, 1);
  typedef UmkaDynArray(const char *) StrArray;
  StrArray *actions_array = (StrArray *)umkaGetParam(params, 2);
  int count = actions_array ? umkaGetDynArrayLen(actions_array) : 0;
  std::vector<std::string> actions;
  if (actions_array && actions_array->data) {
    for (int i = 0; i < count; ++i) {
      if (actions_array->data[i]) actions.push_back(actions_array->data[i]);
    }
  }
  const char *on_result = ParamStr(params, 3);
  bool ok = ScriptHost::ShowActionPrompt(title ? title : "", msg ? msg : "", actions, on_result ? on_result : "");
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_WindowShowQuickPick(UmkaStackSlot *params, UmkaStackSlot *result)
{
  typedef UmkaDynArray(const char *) StrArray;
  StrArray *array = (StrArray *)umkaGetParam(params, 0);
  int count = array ? umkaGetDynArrayLen(array) : 0;
  std::vector<ScriptHost::QuickPickItem> items;
  if (array && array->data) {
    for (int i = 0; i < count; ++i) {
      const char *s = array->data[i];
      if (s) items.push_back({s, s, ""});
    }
  }
  const char *placeholder = ParamStr(params, 1);
  const char *on_result = ParamStr(params, 2);
  bool ok = ScriptHost::ShowQuickPick(items, placeholder ? placeholder : "", on_result ? on_result : "");
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

struct UmkaQuickPickItem {
  const char *id;
  const char *label;
  const char *description;
};

void Umka_WindowShowQuickPickItems(UmkaStackSlot *params, UmkaStackSlot *result)
{
  typedef UmkaDynArray(UmkaQuickPickItem) ItemArray;
  ItemArray *array = (ItemArray *)umkaGetParam(params, 0);
  int count = array ? umkaGetDynArrayLen(array) : 0;
  std::vector<ScriptHost::QuickPickItem> items;
  if (array && array->data) {
    for (int i = 0; i < count; ++i) {
      const auto &it = array->data[i];
      items.push_back({
        it.id ? it.id : "",
        it.label ? it.label : "",
        it.description ? it.description : ""
      });
    }
  }
  const char *placeholder = ParamStr(params, 1);
  const char *on_result = ParamStr(params, 2);
  bool ok = ScriptHost::ShowQuickPick(items, placeholder ? placeholder : "", on_result ? on_result : "");
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

static std::unordered_map<std::string, std::map<std::string, std::vector<LspDiagnostic>>> g_diagnostics_by_file;
static std::function<void(const std::string &file_path)> g_diagnostics_changed_fn;

static std::string _NormalizeDiagPath(std::string_view path)
{
  if (path.empty()) return "";
  std::string p(path);
  if (p.rfind("file://", 0) == 0) {
    p = UriToPath(p);
  }
  std::string root = ScriptHost::GetWorkspaceRoot();
  std::filesystem::path fp(p);
  if (fp.is_relative() && !root.empty()) {
    fp = std::filesystem::path(root) / fp;
  }
  return fp.lexically_normal().string();
}

struct UmkaDiagnostic {
  int64_t startLine;
  int64_t startCol;
  int64_t endLine;
  int64_t endCol;
  const char *message;
  int64_t severity;
  const char *source;
  const char *code;
};

void Umka_DiagnosticsSet(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *file_path = ParamStr(params, 0);
  const char *collection_id = ParamStr(params, 1);
  typedef UmkaDynArray(UmkaDiagnostic) DiagArray;
  DiagArray *array = (DiagArray *)umkaGetParam(params, 2);
  int count = array ? umkaGetDynArrayLen(array) : 0;
  std::vector<LspDiagnostic> diags;
  if (array && array->data) {
    for (int i = 0; i < count; ++i) {
      const auto &d = array->data[i];
      LspDiagnostic diag;
      diag.line_start = (UZ)(d.startLine >= 0 ? d.startLine : 0);
      diag.col_start = (UZ)(d.startCol >= 0 ? d.startCol : 0);
      diag.line_end = (UZ)(d.endLine >= 0 ? d.endLine : diag.line_start);
      diag.col_end = (UZ)(d.endCol >= 0 ? d.endCol : diag.col_start);
      diag.msg = d.message ? d.message : "";
      diag.severity = (int)d.severity;
      if (diag.severity < 1 || diag.severity > 4) diag.severity = 1;
      diag.source = d.source ? d.source : "";
      diag.code = d.code ? d.code : "";
      diags.push_back(std::move(diag));
    }
  }
  bool ok = ScriptHost::SetDiagnostics(file_path ? file_path : "", collection_id ? collection_id : "", diags);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_DiagnosticsClear(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *file_path = ParamStr(params, 0);
  const char *collection_id = ParamStr(params, 1);
  bool ok = ScriptHost::ClearDiagnostics(file_path ? file_path : "", collection_id ? collection_id : "");
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_DiagnosticsClearAll(UmkaStackSlot *params, UmkaStackSlot *result)
{
  bool ok = ScriptHost::ClearAllDiagnostics();
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_DiagnosticsGet(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  const char *file_path = ParamStr(params, 0);
  const char *collection_id = ParamStr(params, 1);
  std::vector<LspDiagnostic> diags = ScriptHost::GetDiagnostics(file_path ? file_path : "", collection_id ? collection_id : "");
  typedef UmkaDynArray(UmkaDiagnostic) DiagArray;
  DiagArray *array = (DiagArray *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *arrayType = umkaGetResultType(params, result);
  umkaMakeDynArray(umka, array, arrayType, (int)diags.size());
  for (size_t i = 0; i < diags.size(); ++i) {
    array->data[i].startLine = (int64_t)diags[i].line_start;
    array->data[i].startCol = (int64_t)diags[i].col_start;
    array->data[i].endLine = (int64_t)diags[i].line_end;
    array->data[i].endCol = (int64_t)diags[i].col_end;
    array->data[i].message = umkaMakeStr(umka, diags[i].msg.c_str());
    array->data[i].severity = (int64_t)diags[i].severity;
    array->data[i].source = umkaMakeStr(umka, diags[i].source.c_str());
    array->data[i].code = umkaMakeStr(umka, diags[i].code.c_str());
  }
}

void Umka_DiagnosticsGetAll(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  const char *file_path = ParamStr(params, 0);
  std::vector<LspDiagnostic> diags = ScriptHost::GetDiagnostics(file_path ? file_path : "", "");
  typedef UmkaDynArray(UmkaDiagnostic) DiagArray;
  DiagArray *array = (DiagArray *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *arrayType = umkaGetResultType(params, result);
  umkaMakeDynArray(umka, array, arrayType, (int)diags.size());
  for (size_t i = 0; i < diags.size(); ++i) {
    array->data[i].startLine = (int64_t)diags[i].line_start;
    array->data[i].startCol = (int64_t)diags[i].col_start;
    array->data[i].endLine = (int64_t)diags[i].line_end;
    array->data[i].endCol = (int64_t)diags[i].col_end;
    array->data[i].message = umkaMakeStr(umka, diags[i].msg.c_str());
    array->data[i].severity = (int64_t)diags[i].severity;
    array->data[i].source = umkaMakeStr(umka, diags[i].source.c_str());
    array->data[i].code = umkaMakeStr(umka, diags[i].code.c_str());
  }
}

struct UmkaDecoration {
  int64_t line;
  int64_t column;
  int64_t kind;
  const char *text;
  uint64_t color;
  uint64_t background;
};

void Umka_DecorationsPermitted(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = 1;
}

void Umka_DecorationsSet(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *file_path = ParamStr(params, 0);
  const char *collection_id = ParamStr(params, 1);
  typedef UmkaDynArray(UmkaDecoration) DecoArray;
  DecoArray *array = (DecoArray *)umkaGetParam(params, 2);
  int count = array ? umkaGetDynArrayLen(array) : 0;
  std::vector<Decoration> decs;
  if (array && array->data) {
    for (int i = 0; i < count; ++i) {
      const auto &d = array->data[i];
      Decoration dec;
      dec.line = (int)(d.line >= 0 ? d.line : 0);
      dec.column = (int)(d.column >= 0 ? d.column : 0);
      dec.kind = (DecorationKind)(d.kind >= 1 && d.kind <= 4 ? d.kind : 1);
      dec.text = d.text ? d.text : "";
      dec.color = (uint32_t)d.color;
      dec.background = (uint32_t)d.background;
      decs.push_back(std::move(dec));
    }
  }
  bool ok = ScriptHost::SetDecorations(file_path ? file_path : "", collection_id ? collection_id : "", decs);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_DecorationsClear(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *file_path = ParamStr(params, 0);
  const char *collection_id = ParamStr(params, 1);
  bool ok = ScriptHost::ClearDecorations(file_path ? file_path : "", collection_id ? collection_id : "");
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_DecorationsClearAll(UmkaStackSlot *params, UmkaStackSlot *result)
{
  bool ok = ScriptHost::ClearAllDecorations();
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_DecorationsGet(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  const char *file_path = ParamStr(params, 0);
  const char *collection_id = ParamStr(params, 1);
  std::vector<Decoration> decs = ScriptHost::GetDecorations(file_path ? file_path : "", collection_id ? collection_id : "");
  typedef UmkaDynArray(UmkaDecoration) DecoArray;
  DecoArray *array = (DecoArray *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *arrayType = umkaGetResultType(params, result);
  umkaMakeDynArray(umka, array, arrayType, (int)decs.size());
  for (size_t i = 0; i < decs.size(); ++i) {
    array->data[i].line = (int64_t)decs[i].line;
    array->data[i].column = (int64_t)decs[i].column;
    array->data[i].kind = (int64_t)decs[i].kind;
    array->data[i].text = umkaMakeStr(umka, decs[i].text.c_str());
    array->data[i].color = decs[i].color;
    array->data[i].background = decs[i].background;
  }
}

void Umka_DecorationsGetAll(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  const char *file_path = ParamStr(params, 0);
  std::vector<Decoration> decs = ScriptHost::GetDecorations(file_path ? file_path : "", "");
  typedef UmkaDynArray(UmkaDecoration) DecoArray;
  DecoArray *array = (DecoArray *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *arrayType = umkaGetResultType(params, result);
  umkaMakeDynArray(umka, array, arrayType, (int)decs.size());
  for (size_t i = 0; i < decs.size(); ++i) {
    array->data[i].line = (int64_t)decs[i].line;
    array->data[i].column = (int64_t)decs[i].column;
    array->data[i].kind = (int64_t)decs[i].kind;
    array->data[i].text = umkaMakeStr(umka, decs[i].text.c_str());
    array->data[i].color = decs[i].color;
    array->data[i].background = decs[i].background;
  }
}

void Umka_DecorationsSetLineBackground(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *file_path = ParamStr(params, 0);
  const char *collection_id = ParamStr(params, 1);
  int64_t line = (int64_t)umkaGetParam(params, 2)->intVal;
  uint32_t color = (uint32_t)umkaGetParam(params, 3)->uintVal;
  Decoration dec;
  dec.line = (int)line;
  dec.kind = DecorationKind::LINE_BACKGROUND;
  dec.color = color;
  bool ok = ScriptHost::AddDecoration(file_path ? file_path : "", collection_id ? collection_id : "", dec);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_DecorationsSetGutterIcon(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *file_path = ParamStr(params, 0);
  const char *collection_id = ParamStr(params, 1);
  int64_t line = (int64_t)umkaGetParam(params, 2)->intVal;
  const char *icon = ParamStr(params, 3);
  uint32_t color = (uint32_t)umkaGetParam(params, 4)->uintVal;
  Decoration dec;
  dec.line = (int)line;
  dec.kind = DecorationKind::GUTTER_ICON;
  dec.text = icon ? icon : "";
  dec.color = color;
  bool ok = ScriptHost::AddDecoration(file_path ? file_path : "", collection_id ? collection_id : "", dec);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_DecorationsSetEolText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *file_path = ParamStr(params, 0);
  const char *collection_id = ParamStr(params, 1);
  int64_t line = (int64_t)umkaGetParam(params, 2)->intVal;
  const char *text = ParamStr(params, 3);
  uint32_t color = (uint32_t)umkaGetParam(params, 4)->uintVal;
  Decoration dec;
  dec.line = (int)line;
  dec.kind = DecorationKind::EOL_TEXT;
  dec.text = text ? text : "";
  dec.color = color;
  bool ok = ScriptHost::AddDecoration(file_path ? file_path : "", collection_id ? collection_id : "", dec);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_DecorationsSetInlayHint(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *file_path = ParamStr(params, 0);
  const char *collection_id = ParamStr(params, 1);
  int64_t line = (int64_t)umkaGetParam(params, 2)->intVal;
  int64_t column = (int64_t)umkaGetParam(params, 3)->intVal;
  const char *text = ParamStr(params, 4);
  uint32_t color = (uint32_t)umkaGetParam(params, 5)->uintVal;
  uint32_t background = (uint32_t)umkaGetParam(params, 6)->uintVal;
  Decoration dec;
  dec.line = (int)line;
  dec.column = (int)column;
  dec.kind = DecorationKind::INLAY_HINT;
  dec.text = text ? text : "";
  dec.color = color;
  dec.background = background;
  bool ok = ScriptHost::AddDecoration(file_path ? file_path : "", collection_id ? collection_id : "", dec);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

bool ValidHandle(int h) { return h >= 0 && h < (int)g_call.widget_arena.size(); }

int PushWidget(DeclarativeWidget w)
{
  g_call.widget_arena.push_back(std::move(w));
  return (int)g_call.widget_arena.size() - 1;
}

void Umka_NewText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = PushWidget(DeclarativeWidget::Text(ParamStr(params, 0)));
}

// ui.newMarkdown(source): markdown laid out at the width its panel gives it.
void Umka_NewMarkdown(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = PushWidget(DeclarativeWidget::Markdown(ParamStr(params, 0)));
}

void Umka_NewButton(UmkaStackSlot *params, UmkaStackSlot *result)
{
  DeclarativeWidget w = DeclarativeWidget::Button(ParamStr(params, 0), ParamStr(params, 1));
  umkaGetResult(params, result)->intVal = PushWidget(std::move(w));
}

void Umka_NewTextInput(UmkaStackSlot *params, UmkaStackSlot *result)
{
  DeclarativeWidget w = DeclarativeWidget::TextInput(ParamStr(params, 0), ParamStr(params, 1), ParamStr(params, 2));
  umkaGetResult(params, result)->intVal = PushWidget(std::move(w));
}

void Umka_NewGap(UmkaStackSlot *params, UmkaStackSlot *result)
{
  float w = (float)umkaGetParam(params, 0)->realVal;
  float h = (float)umkaGetParam(params, 1)->realVal;
  umkaGetResult(params, result)->intVal = PushWidget(DeclarativeWidget::Gap(w, h));
}

void Umka_NewSpacer(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = PushWidget(DeclarativeWidget::Spacer());
}

void Umka_NewRow(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = PushWidget(DeclarativeWidget::Row());
}

void Umka_NewColumn(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = PushWidget(DeclarativeWidget::Column());
}

void Umka_NewModal(UmkaStackSlot *params, UmkaStackSlot *result)
{
  WidgetStyle style;
  style.background_color = 0x2a2e42FF;
  style.border_color = 0x3b4261FF;
  style.padding_x = 16.0f;
  style.padding_y = 16.0f;
  DeclarativeWidget w = DeclarativeWidget::Modal(ParamStr(params, 0), {}, style);
  umkaGetResult(params, result)->intVal = PushWidget(std::move(w));
}

void Umka_AddChild(UmkaStackSlot *params, UmkaStackSlot */*result*/)
{
  int parent = (int)umkaGetParam(params, 0)->intVal;
  int child = (int)umkaGetParam(params, 1)->intVal;
  if (ValidHandle(parent) && ValidHandle(child)) {
    // Widgets are stored by value (DeclarativeWidget's children vector
    // isn't reference-based), so this copies the child's whole subtree
    // into the parent — same as the declarative-literal style the
    // underlying DeclarativeWidget API already uses elsewhere.
    g_call.widget_arena[parent].children.push_back(g_call.widget_arena[child]);
  }
}

void Umka_ShowModal(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int handle = (int)umkaGetParam(params, 0)->intVal;
  std::string on_result = ParamStr(params, 1);
  bool ok = g_call.active_window && g_call.show_modal_fn && ValidHandle(handle);
  if (ok) {
    g_call.show_modal_fn(g_call.active_window, g_call.widget_arena[handle], g_call.active_runner, on_result);
  }
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_CloseModal(UmkaStackSlot */*params*/, UmkaStackSlot */*result*/)
{
  if (g_call.active_window && g_call.close_modal_fn) g_call.close_modal_fn(g_call.active_window);
}

// github.um. The host is set once by ExtHost; a script reaches it only through
// these functions, which take no program, argument or path.

void Umka_GithubAvailable(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = (g_call.github && g_call.github->Available()) ? 1 : 0;
}

void Umka_GithubPermitted(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  umkaGetResult(params, result)->intVal = (g_call.github && runner && g_call.github->Permitted(*runner)) ? 1 : 0;
}

void Umka_GithubListPulls(UmkaStackSlot *params, UmkaStackSlot *result)
{
  GithubRequest request;
  request.kind = GithubRequest::LIST;
  request.req_id = (int)umkaGetParam(params, 0)->intVal;
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.github && runner && g_call.github->Submit(runner, g_call.active_window, std::move(request));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GithubListIssues(UmkaStackSlot *params, UmkaStackSlot *result)
{
  GithubRequest request;
  request.kind = GithubRequest::ISSUES;
  request.req_id = (int)umkaGetParam(params, 0)->intVal;
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.github && runner && g_call.github->Submit(runner, g_call.active_window, std::move(request));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GithubPlanMerge(UmkaStackSlot *params, UmkaStackSlot *result)
{
  GithubRequest request;
  request.kind = GithubRequest::PLAN;
  request.req_id = (int)umkaGetParam(params, 0)->intVal;
  request.upto = (int)umkaGetParam(params, 1)->intVal;
  request.method = ParamStr(params, 2);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.github && runner && g_call.github->Submit(runner, g_call.active_window, std::move(request));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

// git.um. The host is set once by ExtHost; a script reaches it only through
// these functions.

// The shared max_count rule (ScriptHost::MaxCountError) for git.um to raise on: "" when fine.
// Umka's types already reject a missing or wrong-typed argument when the script compiles.
void Umka_GitMaxCountError(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *err = ScriptHost::MaxCountError(umkaGetParam(params, 0)->intVal);
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umkaGetInstance(result), err ? err : "");
}

void Umka_GitAvailable(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = (g_call.git && g_call.git->Available()) ? 1 : 0;
}

void Umka_GitPermitted(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  umkaGetResult(params, result)->intVal = (g_call.git && runner && g_call.git->Permitted(*runner)) ? 1 : 0;
}

void Umka_GitGetStatus(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitStatusRequest(req_id));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitGetBranches(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitBranchesRequest(req_id));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitGetCommits(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  int max_count = (int)umkaGetParam(params, 1)->intVal;
  const char *ref = ParamStr(params, 2);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitCommitsRequest(req_id, max_count, ref));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitGetStashes(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitStashesRequest(req_id));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitGetDiff(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *path = ParamStr(params, 1);
  bool staged = umkaGetParam(params, 2)->intVal != 0;
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitDiffRequest(req_id, path, staged));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitStageFile(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *path = ParamStr(params, 1);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitStageFileRequest(req_id, path));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitUnstageFile(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *path = ParamStr(params, 1);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitUnstageFileRequest(req_id, path));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitDiscardFile(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *path = ParamStr(params, 1);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitDiscardFileRequest(req_id, path));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitShowCommit(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *ref = ParamStr(params, 1);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitShowCommitRequest(req_id, ref));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitGetFileHistory(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *path = ParamStr(params, 1);
  int max_count = (int)umkaGetParam(params, 2)->intVal;
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitFileHistoryRequest(req_id, path, max_count));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitShowCommitFile(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *hash = ParamStr(params, 1);
  const char *path = ParamStr(params, 2);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitShowCommitFileRequest(req_id, hash, path));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

// Synchronous: opens a repository file in the editor, so a script need not know the repo root.
void Umka_GitOpenFile(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  std::string path = (g_call.git && runner && g_call.active_window && g_call.open_file_fn)
    ? g_call.git->RepoFilePath(*runner, g_call.active_window, ParamStr(params, 0)) : "";
  if (!path.empty()) g_call.open_file_fn(g_call.active_window, path);
  umkaGetResult(params, result)->intVal = path.empty() ? 0 : 1;
}

// Synchronous, like openFile, and jumps to the file's first change or conflict.
void Umka_GitOpenConflict(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  std::string path = (g_call.git && runner && g_call.active_window && g_call.git->open_conflict)
    ? g_call.git->RepoFilePath(*runner, g_call.active_window, ParamStr(params, 0)) : "";
  if (!path.empty()) g_call.git->open_conflict(g_call.active_window, path);
  umkaGetResult(params, result)->intVal = path.empty() ? 0 : 1;
}

// Synchronous and cheap: called from a panel's render. "" when no real file is active.
void Umka_GitActiveFile(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  std::string path = (g_call.git && runner && runner->Has(Capability::GIT))
    ? g_call.git->ActiveRepoFile(runner->plugin_name, g_call.active_window) : "";
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, path.c_str());
}

void Umka_GitStageAll(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitStageAllRequest(req_id));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitCommit(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *msg = ParamStr(params, 1);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitCommitRequest(req_id, msg));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitSwitchBranch(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *branch = ParamStr(params, 1);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitSwitchBranchRequest(req_id, branch));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitCreateBranch(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *branch = ParamStr(params, 1);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitCreateBranchRequest(req_id, branch));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitStash(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *msg = ParamStr(params, 1);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitStashRequest(req_id, msg));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitStashPop(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *stash_ref = ParamStr(params, 1);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitStashPopRequest(req_id, stash_ref));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitStashDrop(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *stash_ref = ParamStr(params, 1);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitStashDropRequest(req_id, stash_ref));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitFetch(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *rem = ParamStr(params, 1);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitFetchRequest(req_id, rem));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitPull(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *rem = ParamStr(params, 1);
  const char *branch = ParamStr(params, 2);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitPullRequest(req_id, rem, branch));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GitPush(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int req_id = (int)umkaGetParam(params, 0)->intVal;
  const char *rem = ParamStr(params, 1);
  const char *branch = ParamStr(params, 2);
  bool up = umkaGetParam(params, 3)->intVal != 0;
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = g_call.git && runner && g_call.git->Submit(runner, g_call.active_window, GitPushRequest(req_id, rem, branch, up));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

// git::parse* and github::parse*: the payload parsers Lua has, through the
// shared ParseGit*Text / ParseGithub*Text. Each C struct mirrors the Umka type
// declared in GitModuleSource / GithubModuleSource field for field (Umka's
// bool is one byte and int is 64 bits, laid out as C lays them out).

typedef UmkaDynArray(const char *) UmkaStrArray;

void FillUmkaStrArray(Umka *umka, UmkaStrArray *array, const UmkaType *type, const std::vector<std::string> &items)
{
  umkaMakeDynArray(umka, array, type, (int)items.size());
  for (size_t i = 0; i < items.size(); i++) array->data[i] = umkaMakeStr(umka, items[i].c_str());
}

struct UmkaGitStatusFile {
  bool staged;
  const char *state;
  const char *path;
};

struct UmkaGitStatus {
  bool hasBranch;
  const char *branch;
  int64_t ahead;
  int64_t behind;
  const char *upstream;
  UmkaDynArray(UmkaGitStatusFile) files;
};

struct UmkaGitBranches {
  bool hasCurrent;
  const char *current;
  UmkaStrArray branches;
};

struct UmkaGitCommit {
  const char *hash;
  const char *shortHash;
  const char *author;
  const char *date;
  const char *summary;
};

struct UmkaGitStash {
  const char *index;
  const char *date;
  const char *message;
};

struct UmkaGithubPull {
  int64_t number;
  const char *head;
  const char *base;
  bool draft;
};

struct UmkaGithubPulls {
  bool hasRepo;
  const char *repo;
  UmkaDynArray(UmkaGithubPull) pulls;
};

struct UmkaGithubIssue {
  int64_t number;
  const char *title;
  const char *author;
  UmkaStrArray labels;
  const char *url;
  int64_t updatedAt;
};

struct UmkaGithubIssues {
  bool hasRepo;
  const char *repo;
  UmkaDynArray(UmkaGithubIssue) issues;
};

void Umka_GitParseStatus(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  GitStatusPayload parsed = ParseGitStatusText(ParamStr(params, 0));
  auto *out = (UmkaGitStatus *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *type = umkaGetResultType(params, result);
  out->hasBranch = parsed.has_branch;
  out->branch = umkaMakeStr(umka, parsed.branch.c_str());
  out->ahead = parsed.ahead;
  out->behind = parsed.behind;
  out->upstream = umkaMakeStr(umka, parsed.upstream.c_str());
  umkaMakeDynArray(umka, &out->files, umkaGetFieldType(type, "files"), (int)parsed.files.size());
  for (size_t i = 0; i < parsed.files.size(); i++) {
    out->files.data[i].staged = parsed.files[i].staged;
    out->files.data[i].state = umkaMakeStr(umka, parsed.files[i].state.c_str());
    out->files.data[i].path = umkaMakeStr(umka, parsed.files[i].path.c_str());
  }
}

void Umka_GitParseBranches(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  GitBranchesPayload parsed = ParseGitBranchesText(ParamStr(params, 0));
  auto *out = (UmkaGitBranches *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *type = umkaGetResultType(params, result);
  out->hasCurrent = parsed.has_current;
  out->current = umkaMakeStr(umka, parsed.current.c_str());
  FillUmkaStrArray(umka, &out->branches, umkaGetFieldType(type, "branches"), parsed.branches);
}

void Umka_GitParseCommits(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::vector<GitCommitRow> commits = ParseGitCommitsText(ParamStr(params, 0));
  typedef UmkaDynArray(UmkaGitCommit) CommitArray;
  auto *array = (CommitArray *)umkaGetResult(params, result)->ptrVal;
  umkaMakeDynArray(umka, array, umkaGetResultType(params, result), (int)commits.size());
  for (size_t i = 0; i < commits.size(); i++) {
    array->data[i].hash = umkaMakeStr(umka, commits[i].hash.c_str());
    array->data[i].shortHash = umkaMakeStr(umka, commits[i].short_hash.c_str());
    array->data[i].author = umkaMakeStr(umka, commits[i].author.c_str());
    array->data[i].date = umkaMakeStr(umka, commits[i].date.c_str());
    array->data[i].summary = umkaMakeStr(umka, commits[i].summary.c_str());
  }
}

void Umka_GitParseStashes(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::vector<GitStashRow> stashes = ParseGitStashesText(ParamStr(params, 0));
  typedef UmkaDynArray(UmkaGitStash) StashArray;
  auto *array = (StashArray *)umkaGetResult(params, result)->ptrVal;
  umkaMakeDynArray(umka, array, umkaGetResultType(params, result), (int)stashes.size());
  for (size_t i = 0; i < stashes.size(); i++) {
    array->data[i].index = umkaMakeStr(umka, stashes[i].index.c_str());
    array->data[i].date = umkaMakeStr(umka, stashes[i].date.c_str());
    array->data[i].message = umkaMakeStr(umka, stashes[i].message.c_str());
  }
}

void Umka_GithubParsePulls(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  GithubPullsPayload parsed = ParseGithubPullsText(ParamStr(params, 0));
  auto *out = (UmkaGithubPulls *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *type = umkaGetResultType(params, result);
  out->hasRepo = parsed.has_repo;
  out->repo = umkaMakeStr(umka, parsed.repo.c_str());
  umkaMakeDynArray(umka, &out->pulls, umkaGetFieldType(type, "pulls"), (int)parsed.pulls.size());
  for (size_t i = 0; i < parsed.pulls.size(); i++) {
    out->pulls.data[i].number = parsed.pulls[i].number;
    out->pulls.data[i].head = umkaMakeStr(umka, parsed.pulls[i].head.c_str());
    out->pulls.data[i].base = umkaMakeStr(umka, parsed.pulls[i].base.c_str());
    out->pulls.data[i].draft = parsed.pulls[i].draft;
  }
}

void Umka_GithubParseIssues(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  GithubIssuesPayload parsed = ParseGithubIssuesText(ParamStr(params, 0));
  auto *out = (UmkaGithubIssues *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *type = umkaGetResultType(params, result);
  const UmkaType *issues_type = umkaGetFieldType(type, "issues");
  const UmkaType *labels_type = umkaGetFieldType(umkaGetBaseType(issues_type), "labels");
  out->hasRepo = parsed.has_repo;
  out->repo = umkaMakeStr(umka, parsed.repo.c_str());
  umkaMakeDynArray(umka, &out->issues, issues_type, (int)parsed.issues.size());
  for (size_t i = 0; i < parsed.issues.size(); i++) {
    const GithubIssueRow &issue = parsed.issues[i];
    UmkaGithubIssue &dst = out->issues.data[i];
    dst.number = issue.number;
    dst.title = umkaMakeStr(umka, issue.title.c_str());
    dst.author = umkaMakeStr(umka, issue.author.c_str());
    FillUmkaStrArray(umka, &dst.labels, labels_type, issue.labels);
    dst.url = umkaMakeStr(umka, issue.url.c_str());
    dst.updatedAt = issue.updated_at;
  }
}

void Umka_GithubParsePlan(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  auto *array = (UmkaStrArray *)umkaGetResult(params, result)->ptrVal;
  FillUmkaStrArray(umka, array, umkaGetResultType(params, result), ParseGithubPlanText(ParamStr(params, 0)));
}

} // namespace

namespace ScriptHost {
using namespace UmkaHostApi;

} // namespace ScriptHost

namespace UmkaHostApi {
using namespace ScriptHost;
const char *GithubModuleSource()
{
  return
    "fn available*(): bool\n"
    "fn permitted*(): bool\n"
    "fn listPulls*(reqId: int): bool\n"
    "fn listIssues*(reqId: int): bool\n"
    "fn planMerge*(reqId: int, upto: int, method: str): bool\n"
    "\n"
    "type Pull* = struct {\n"
    "  number: int\n"
    "  head: str\n"
    "  base: str\n"
    "  draft: bool\n"
    "}\n"
    "type Pulls* = struct {\n"
    "  hasRepo: bool\n"
    "  repo: str\n"
    "  pulls: []Pull\n"
    "}\n"
    "type Issue* = struct {\n"
    "  number: int\n"
    "  title: str\n"
    "  author: str\n"
    "  labels: []str\n"
    "  url: str\n"
    "  updatedAt: int\n"
    "}\n"
    "type Issues* = struct {\n"
    "  hasRepo: bool\n"
    "  repo: str\n"
    "  issues: []Issue\n"
    "}\n"
    "fn __github_parsePulls(payload: str): Pulls\n"
    "fn __github_parseIssues(payload: str): Issues\n"
    "fn __github_parsePlan(payload: str): []str\n"
    "fn parsePulls*(payload: str): Pulls { return __github_parsePulls(payload) }\n"
    "fn parseIssues*(payload: str): Issues { return __github_parseIssues(payload) }\n"
    "fn parsePlan*(payload: str): []str { return __github_parsePlan(payload) }\n";
}
} // namespace UmkaHostApi

namespace ScriptHost {

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterGithubModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("github.um", GithubModuleSource());
  ok = runner.AddFunc("available", &Umka_GithubAvailable) && ok;
  ok = runner.AddFunc("permitted", &Umka_GithubPermitted) && ok;
  ok = runner.AddFunc("listPulls", &Umka_GithubListPulls) && ok;
  ok = runner.AddFunc("listIssues", &Umka_GithubListIssues) && ok;
  ok = runner.AddFunc("planMerge", &Umka_GithubPlanMerge) && ok;
  ok = runner.AddFunc("__github_parsePulls", &Umka_GithubParsePulls) && ok;
  ok = runner.AddFunc("__github_parseIssues", &Umka_GithubParseIssues) && ok;
  ok = runner.AddFunc("__github_parsePlan", &Umka_GithubParsePlan) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

void SetGithubHost(GithubHost *host)
{
  g_call.github = host;
}

GithubHost *GetGithubHost()
{
  return g_call.github;
}

} // namespace ScriptHost

namespace UmkaHostApi {
const char *GitModuleSource()
{
  return
    "fn __git_maxCountError(maxCount: int): str\n"
    "fn __git_available(): bool\n"
    "fn __git_permitted(): bool\n"
    "fn __git_getStatus(reqId: int): bool\n"
    "fn __git_getBranches(reqId: int): bool\n"
    "fn __git_getCommits(reqId: int, maxCount: int, ref: str): bool\n"
    "fn __git_getStashes(reqId: int): bool\n"
    "fn __git_getDiff(reqId: int, path: str, staged: bool): bool\n"
    "fn __git_stageFile(reqId: int, path: str): bool\n"
    "fn __git_unstageFile(reqId: int, path: str): bool\n"
    "fn __git_discardFile(reqId: int, path: str): bool\n"
    "fn __git_showCommit(reqId: int, hash: str): bool\n"
    "fn __git_getFileHistory(reqId: int, path: str, maxCount: int): bool\n"
    "fn __git_showCommitFile(reqId: int, hash: str, path: str): bool\n"
    "fn __git_openFile(path: str): bool\n"
    "fn __git_openConflict(path: str): bool\n"
    "fn __git_activeFile(): str\n"
    "fn __git_stageAll(reqId: int): bool\n"
    "fn __git_commit(reqId: int, message: str): bool\n"
    "fn __git_switchBranch(reqId: int, branch: str): bool\n"
    "fn __git_createBranch(reqId: int, branch: str): bool\n"
    "fn __git_stash(reqId: int, message: str): bool\n"
    "fn __git_stashPop(reqId: int, stashRef: str): bool\n"
    "fn __git_stashDrop(reqId: int, stashRef: str): bool\n"
    "fn __git_fetch(reqId: int, remote: str): bool\n"
    "fn __git_pull(reqId: int, remote: str, branch: str): bool\n"
    "fn __git_push(reqId: int, remote: str, branch: str, setUpstream: bool): bool\n"
    "\n"
    "type StatusFile* = struct {\n"
    "  staged: bool\n"
    "  state: str\n"
    "  path: str\n"
    "}\n"
    "type Status* = struct {\n"
    "  hasBranch: bool\n"
    "  branch: str\n"
    "  ahead: int\n"
    "  behind: int\n"
    "  upstream: str\n"
    "  files: []StatusFile\n"
    "}\n"
    "type Branches* = struct {\n"
    "  hasCurrent: bool\n"
    "  current: str\n"
    "  branches: []str\n"
    "}\n"
    "type Commit* = struct {\n"
    "  hash: str\n"
    "  shortHash: str\n"
    "  author: str\n"
    "  date: str\n"
    "  summary: str\n"
    "}\n"
    "type Stash* = struct {\n"
    "  index: str\n"
    "  date: str\n"
    "  message: str\n"
    "}\n"
    "fn __git_parseStatus(payload: str): Status\n"
    "fn __git_parseBranches(payload: str): Branches\n"
    "fn __git_parseCommits(payload: str): []Commit\n"
    "fn __git_parseStashes(payload: str): []Stash\n"
    "\n"
    "fn available*(): bool { return __git_available() }\n"
    "fn permitted*(): bool { return __git_permitted() }\n"
    "fn getStatus*(reqId: int): bool { return __git_getStatus(reqId) }\n"
    "fn getBranches*(reqId: int): bool { return __git_getBranches(reqId) }\n"
    "fn getCommits*(reqId: int, maxCount: int, ref: str): bool {\n"
    "  err := __git_maxCountError(maxCount)\n"
    "  if err != \"\" { exit(1, err) }\n"
    "  return __git_getCommits(reqId, maxCount, ref)\n"
    "}\n"
    "fn getStashes*(reqId: int): bool { return __git_getStashes(reqId) }\n"
    "fn getDiff*(reqId: int, path: str, staged: bool): bool { return __git_getDiff(reqId, path, staged) }\n"
    "fn stageFile*(reqId: int, path: str): bool { return __git_stageFile(reqId, path) }\n"
    "fn unstageFile*(reqId: int, path: str): bool { return __git_unstageFile(reqId, path) }\n"
    "fn discardFile*(reqId: int, path: str): bool { return __git_discardFile(reqId, path) }\n"
    "fn showCommit*(reqId: int, hash: str): bool { return __git_showCommit(reqId, hash) }\n"
    "fn getFileHistory*(reqId: int, path: str, maxCount: int): bool {\n"
    "  err := __git_maxCountError(maxCount)\n"
    "  if err != \"\" { exit(1, err) }\n"
    "  return __git_getFileHistory(reqId, path, maxCount)\n"
    "}\n"
    "fn showCommitFile*(reqId: int, hash: str, path: str): bool { return __git_showCommitFile(reqId, hash, path) }\n"
    "fn openFile*(path: str): bool { return __git_openFile(path) }\n"
    "fn openConflict*(path: str): bool { return __git_openConflict(path) }\n"
    "fn activeFile*(): str { return __git_activeFile() }\n"
    "fn stageAll*(reqId: int): bool { return __git_stageAll(reqId) }\n"
    "fn commit*(reqId: int, message: str): bool { return __git_commit(reqId, message) }\n"
    "fn switchBranch*(reqId: int, branch: str): bool { return __git_switchBranch(reqId, branch) }\n"
    "fn createBranch*(reqId: int, branch: str): bool { return __git_createBranch(reqId, branch) }\n"
    "fn stash*(reqId: int, message: str): bool { return __git_stash(reqId, message) }\n"
    "fn stashPop*(reqId: int, stashRef: str): bool { return __git_stashPop(reqId, stashRef) }\n"
    "fn stashDrop*(reqId: int, stashRef: str): bool { return __git_stashDrop(reqId, stashRef) }\n"
    "fn fetch*(reqId: int, remote: str): bool { return __git_fetch(reqId, remote) }\n"
    "fn pull*(reqId: int, remote: str, branch: str): bool { return __git_pull(reqId, remote, branch) }\n"
    "fn push*(reqId: int, remote: str, branch: str, setUpstream: bool): bool { return __git_push(reqId, remote, branch, setUpstream) }\n"
    "fn parseStatus*(payload: str): Status { return __git_parseStatus(payload) }\n"
    "fn parseBranches*(payload: str): Branches { return __git_parseBranches(payload) }\n"
    "fn parseCommits*(payload: str): []Commit { return __git_parseCommits(payload) }\n"
    "fn parseStashes*(payload: str): []Stash { return __git_parseStashes(payload) }\n";
}
} // namespace UmkaHostApi

namespace ScriptHost {

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterGitModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("git.um", GitModuleSource());
  ok = runner.AddFunc("__git_maxCountError", &Umka_GitMaxCountError) && ok;
  ok = runner.AddFunc("__git_available", &Umka_GitAvailable) && ok;
  ok = runner.AddFunc("__git_permitted", &Umka_GitPermitted) && ok;
  ok = runner.AddFunc("__git_getStatus", &Umka_GitGetStatus) && ok;
  ok = runner.AddFunc("__git_getBranches", &Umka_GitGetBranches) && ok;
  ok = runner.AddFunc("__git_getCommits", &Umka_GitGetCommits) && ok;
  ok = runner.AddFunc("__git_getStashes", &Umka_GitGetStashes) && ok;
  ok = runner.AddFunc("__git_getDiff", &Umka_GitGetDiff) && ok;
  ok = runner.AddFunc("__git_stageFile", &Umka_GitStageFile) && ok;
  ok = runner.AddFunc("__git_unstageFile", &Umka_GitUnstageFile) && ok;
  ok = runner.AddFunc("__git_discardFile", &Umka_GitDiscardFile) && ok;
  ok = runner.AddFunc("__git_showCommit", &Umka_GitShowCommit) && ok;
  ok = runner.AddFunc("__git_getFileHistory", &Umka_GitGetFileHistory) && ok;
  ok = runner.AddFunc("__git_showCommitFile", &Umka_GitShowCommitFile) && ok;
  ok = runner.AddFunc("__git_openFile", &Umka_GitOpenFile) && ok;
  ok = runner.AddFunc("__git_openConflict", &Umka_GitOpenConflict) && ok;
  ok = runner.AddFunc("__git_activeFile", &Umka_GitActiveFile) && ok;
  ok = runner.AddFunc("__git_stageAll", &Umka_GitStageAll) && ok;
  ok = runner.AddFunc("__git_commit", &Umka_GitCommit) && ok;
  ok = runner.AddFunc("__git_switchBranch", &Umka_GitSwitchBranch) && ok;
  ok = runner.AddFunc("__git_createBranch", &Umka_GitCreateBranch) && ok;
  ok = runner.AddFunc("__git_stash", &Umka_GitStash) && ok;
  ok = runner.AddFunc("__git_stashPop", &Umka_GitStashPop) && ok;
  ok = runner.AddFunc("__git_stashDrop", &Umka_GitStashDrop) && ok;
  ok = runner.AddFunc("__git_fetch", &Umka_GitFetch) && ok;
  ok = runner.AddFunc("__git_pull", &Umka_GitPull) && ok;
  ok = runner.AddFunc("__git_push", &Umka_GitPush) && ok;
  ok = runner.AddFunc("__git_parseStatus", &Umka_GitParseStatus) && ok;
  ok = runner.AddFunc("__git_parseBranches", &Umka_GitParseBranches) && ok;
  ok = runner.AddFunc("__git_parseCommits", &Umka_GitParseCommits) && ok;
  ok = runner.AddFunc("__git_parseStashes", &Umka_GitParseStashes) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

void SetGitHost(GitHost *host)
{
  g_call.git = host;
}

GitHost *GetGitHost()
{
  return g_call.git;
}

void SetTaskHost(TaskHost *host)
{
  g_call.tasks = host;
}

TaskHost *GetTaskHost()
{
  return g_call.tasks;
}

// storage.um. A plugin's files live under the project folder, in a folder named
// for the plugin, so one plugin cannot name another's. The script gives only a
// key; the path is built here.
constexpr size_t kMaxStorageBytes = 1024 * 1024;
std::function<std::string(RedactorWindow *)> g_project_root_fn;

bool ValidStorageName(const std::string &name)
{
  if (name.empty() || name.size() > 64) return false;
  for (char c : name) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_' && c != '-') return false;
  }
  return true;
}

std::string StorageDir(const std::string &plugin_name, bool has_permission, RedactorWindow *win)
{
  if (plugin_name.empty() || !win || !g_project_root_fn) {
    Doctor::LogWarning("storage: no plugin or window to store in");
    return "";
  }
  if (!has_permission) {
    Doctor::LogWarning("storage: plugin '%s' didn't declare permissions = [\"storage\"]", plugin_name.c_str());
    return "";
  }
  if (!ValidStorageName(plugin_name)) {
    Doctor::LogWarning("storage: invalid plugin name '%s'", plugin_name.c_str());
    return "";
  }
  std::string root = g_project_root_fn(win);
  if (root.empty()) {
    Doctor::LogWarning("storage: no project folder is open");
    return "";
  }
  return root + "/.redactor/plugins/" + plugin_name;
}

std::string StoragePath(const std::string &plugin_name, bool has_permission, const std::string &key, RedactorWindow *win)
{
  if (!ValidStorageName(key)) {
    Doctor::LogWarning("storage: refused key '%s' from plugin '%s'", key.c_str(), plugin_name.c_str());
    return "";
  }
  std::string dir = StorageDir(plugin_name, has_permission, win);
  if (dir.empty()) return "";
  return dir + "/" + key + ".txt";
}

bool StorageHasKey(const std::string &plugin_name, bool has_permission, const std::string &key, RedactorWindow *win)
{
  std::string path = StoragePath(plugin_name, has_permission, key, win);
  if (path.empty()) return false;
  std::error_code ec;
  return std::filesystem::exists(path, ec) && std::filesystem::is_regular_file(path, ec);
}

std::string StorageReadText(const std::string &plugin_name, bool has_permission, const std::string &key, RedactorWindow *win)
{
  std::string path = StoragePath(plugin_name, has_permission, key, win);
  if (!path.empty()) {
    if (auto content = FS::ReadRawFileString(path)) return std::move(*content);
  }
  return "";
}

bool StorageWriteText(const std::string &plugin_name, bool has_permission, const std::string &key, const std::string &text, RedactorWindow *win)
{
  if (text.size() > kMaxStorageBytes) {
    Doctor::LogWarning("storage: value for key '%s' exceeds 1MB limit", key.c_str());
    return false;
  }
  std::string path = StoragePath(plugin_name, has_permission, key, win);
  if (path.empty()) return false;
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
  if (!ec) {
    std::vector<U8> bytes(text.begin(), text.end());
    return FS::WriteRawFile(path, bytes);
  }
  return false;
}

bool StorageDeleteKey(const std::string &plugin_name, bool has_permission, const std::string &key, RedactorWindow *win)
{
  std::string path = StoragePath(plugin_name, has_permission, key, win);
  if (path.empty()) return false;
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) return true;
  return std::filesystem::remove(path, ec);
}

std::vector<std::string> StorageListKeys(const std::string &plugin_name, bool has_permission, RedactorWindow *win)
{
  std::string dir = StorageDir(plugin_name, has_permission, win);
  if (dir.empty()) return {};
  std::vector<std::string> keys;
  std::error_code ec;
  if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) return {};
  for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec) break;
    if (entry.is_regular_file(ec)) {
      std::string filename = entry.path().filename().string();
      if (filename.size() > 4 && filename.substr(filename.size() - 4) == ".txt") {
        std::string key = filename.substr(0, filename.size() - 4);
        if (ValidStorageName(key)) keys.push_back(std::move(key));
      }
    }
  }
  std::sort(keys.begin(), keys.end());
  return keys;
}

void Umka_ReadText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  bool has_perm = runner && runner->Has(Capability::STORAGE);
  std::string text = ScriptHost::StorageReadText(plugin_name, has_perm, ParamStr(params, 0), g_call.active_window);
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, text.c_str());
}

void Umka_WriteText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  bool has_perm = runner && runner->Has(Capability::STORAGE);
  bool ok = ScriptHost::StorageWriteText(plugin_name, has_perm, ParamStr(params, 0), ParamStr(params, 1), g_call.active_window);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_DeleteKey(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  bool has_perm = runner && runner->Has(Capability::STORAGE);
  bool ok = ScriptHost::StorageDeleteKey(plugin_name, has_perm, ParamStr(params, 0), g_call.active_window);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_StorageListKeys(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  bool has_perm = runner && runner->Has(Capability::STORAGE);
  std::vector<std::string> keys = ScriptHost::StorageListKeys(plugin_name, has_perm, g_call.active_window);
  typedef UmkaDynArray(const char *) StrArray;
  StrArray *array = (StrArray *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *arrayType = umkaGetResultType(params, result);
  umkaMakeDynArray(umka, array, arrayType, (int)keys.size());
  for (size_t i = 0; i < keys.size(); ++i) {
    array->data[i] = umkaMakeStr(umka, keys[i].c_str());
  }
}

void Umka_HasKey(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  bool has_perm = runner && runner->Has(Capability::STORAGE);
  bool ok = ScriptHost::StorageHasKey(plugin_name, has_perm, ParamStr(params, 0), g_call.active_window);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

// config.um. Allows plugins to query and set persistent configuration values,
// initialized with manifest [[configuration]] defaults and saved to
// <project>/.redactor/plugins/<plugin>/config.toml.
static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> g_manifest_config_defaults;
static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> g_manifest_config_types;
static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> g_config_cache;
static std::unordered_map<std::string, bool> g_config_loaded;
static std::unordered_map<std::string, WeakRef<UmkaRunner>> g_plugin_umka_runners;
static std::unordered_map<std::string, WeakRef<LuaRunner>> g_plugin_lua_runners;

void RegisterUmkaRunner(const std::string &plugin_name, WeakRef<UmkaRunner> runner)
{
  if (!plugin_name.empty()) {
    g_plugin_umka_runners[plugin_name] = runner;
  }
}

void RegisterLuaRunner(const std::string &plugin_name, WeakRef<LuaRunner> runner)
{
  if (!plugin_name.empty()) {
    g_plugin_lua_runners[plugin_name] = runner;
  }
}

RefCnt<UmkaRunner> GetUmkaRunner(const std::string &plugin_name)
{
  auto it = g_plugin_umka_runners.find(plugin_name);
  if (it != g_plugin_umka_runners.end()) {
    return it->second.Lock();
  }
  return {};
}

RefCnt<LuaRunner> GetLuaRunner(const std::string &plugin_name)
{
  auto it = g_plugin_lua_runners.find(plugin_name);
  if (it != g_plugin_lua_runners.end()) {
    return it->second.Lock();
  }
  return {};
}

static bool ValidConfigKey(const std::string &key)
{
  if (key.empty() || key.size() > 128) return false;
  if (key.front() == '.' || key.back() == '.') return false;
  for (size_t i = 0; i < key.size(); ++i) {
    char c = key[i];
    if (c == '.' && i + 1 < key.size() && key[i + 1] == '.') return false;
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) {
      return false;
    }
  }
  return true;
}

static std::string ConfigDir(const std::string &plugin_name, RedactorWindow *win)
{
  if (plugin_name.empty() || !ValidStorageName(plugin_name)) return "";
  std::string root = g_project_root_fn ? g_project_root_fn(win) : "";
  if (!root.empty()) {
    return root + "/.redactor/plugins/" + plugin_name;
  }
  return "";
}

static std::string ConfigPath(const std::string &plugin_name, RedactorWindow *win)
{
  std::string dir = ConfigDir(plugin_name, win);
  if (dir.empty()) return "";
  return dir + "/config.toml";
}

static std::string TomlEscape(const std::string &s)
{
  std::string out;
  out.reserve(s.size() + 2);
  for (char c : s) {
    if (c == '"') out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else out += c;
  }
  return out;
}

static void LoadTomlTable(toml_table_t *tbl, const std::string &prefix, std::unordered_map<std::string, std::string> &cache)
{
  if (!tbl) return;
  int count = toml_table_len(tbl);
  for (int i = 0; i < count; ++i) {
    int klen = 0;
    const char *k = toml_table_key(tbl, i, &klen);
    if (!k) continue;
    std::string raw_key(k, klen);
    std::string full_key = prefix.empty() ? raw_key : (prefix + "." + raw_key);

    toml_table_t *sub_tbl = toml_table_table(tbl, k);
    if (sub_tbl) {
      LoadTomlTable(sub_tbl, full_key, cache);
      continue;
    }

    if (auto s = TomlString(tbl, k)) {
      cache[full_key] = *s;
    } else {
      toml_value_t b = toml_table_bool(tbl, k);
      if (b.ok) {
        cache[full_key] = b.u.b ? "true" : "false";
      } else {
        toml_value_t iv = toml_table_int(tbl, k);
        if (iv.ok) {
          cache[full_key] = std::to_string(iv.u.i);
        } else {
          toml_value_t dv = toml_table_double(tbl, k);
          if (dv.ok) {
            cache[full_key] = std::to_string(dv.u.d);
          }
        }
      }
    }
  }
}

static void EnsureConfigLoaded(const std::string &plugin_name, RedactorWindow *win)
{
  if (g_config_loaded[plugin_name]) return;
  g_config_loaded[plugin_name] = true;

  std::string path = ConfigPath(plugin_name, win);
  if (path.empty()) return;

  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) return;

  auto content = FS::ReadRawFileString(path);
  if (!content) return;

  char error_buf[256];
  TomlDoc doc(toml_parse((char *)content->c_str(), error_buf, sizeof(error_buf)));
  if (!doc.table) return;

  LoadTomlTable(doc.table, "", g_config_cache[plugin_name]);
}

static void NotifyConfigChanged(const std::string &plugin_name, const std::string &key, const std::string &value)
{
  thread_local bool s_in_config_changed = false;
  if (s_in_config_changed) return;
  s_in_config_changed = true;

  // 1. Umka runner
  RefCnt<UmkaRunner> active_u = g_call.active_runner.Lock();
  if (active_u && active_u->plugin_name == plugin_name) {
    if (active_u->HasEntry("onConfigChanged")) {
      active_u->CallEntryWithStrArgs("onConfigChanged", {key, value});
    }
  } else {
    auto it = g_plugin_umka_runners.find(plugin_name);
    if (it != g_plugin_umka_runners.end()) {
      if (auto u = it->second.Lock()) {
        if (u->HasEntry("onConfigChanged")) {
          u->CallEntryWithStrArgs("onConfigChanged", {key, value});
        }
      }
    }
  }

  // 2. Lua runner
  RefCnt<LuaRunner> active_l = LuaHostApi::GetActiveRunner().Lock();
  if (active_l && active_l->plugin_name == plugin_name) {
    if (active_l->HasEntry("onConfigChanged")) {
      active_l->CallEntryWithStrArgs("onConfigChanged", {key, value});
    }
  } else {
    auto it = g_plugin_lua_runners.find(plugin_name);
    if (it != g_plugin_lua_runners.end()) {
      if (auto l = it->second.Lock()) {
        if (l->HasEntry("onConfigChanged")) {
          l->CallEntryWithStrArgs("onConfigChanged", {key, value});
        }
      }
    }
  }

  s_in_config_changed = false;
}

void SetManifestConfigDefault(const std::string &plugin_name, const std::string &key, const std::string &val)
{
  if (!plugin_name.empty() && !key.empty()) {
    g_manifest_config_defaults[plugin_name][key] = val;
  }
}

std::string GetManifestConfigDefault(const std::string &plugin_name, const std::string &key)
{
  auto it_p = g_manifest_config_defaults.find(plugin_name);
  if (it_p != g_manifest_config_defaults.end()) {
    auto it_k = it_p->second.find(key);
    if (it_k != it_p->second.end()) return it_k->second;
  }
  return "";
}

void SetManifestConfigType(const std::string &plugin_name, const std::string &key, const std::string &type)
{
  if (!plugin_name.empty() && !key.empty()) {
    g_manifest_config_types[plugin_name][key] = type;
  }
}

std::string GetManifestConfigType(const std::string &plugin_name, const std::string &key)
{
  auto it_p = g_manifest_config_types.find(plugin_name);
  if (it_p != g_manifest_config_types.end()) {
    auto it_k = it_p->second.find(key);
    if (it_k != it_p->second.end()) return it_k->second;
  }
  return "string";
}

void ClearConfigCache()
{
  g_manifest_config_defaults.clear();
  g_manifest_config_types.clear();
  g_config_cache.clear();
  g_config_loaded.clear();
  g_plugin_umka_runners.clear();
  g_plugin_lua_runners.clear();
}

std::string ConfigGet(const std::string &plugin_name, const std::string &key, const std::string &default_val, RedactorWindow *win)
{
  if (plugin_name.empty() || key.empty()) return default_val;
  EnsureConfigLoaded(plugin_name, win);

  auto it_p = g_config_cache.find(plugin_name);
  if (it_p != g_config_cache.end()) {
    auto it_k = it_p->second.find(key);
    if (it_k != it_p->second.end()) return it_k->second;
  }

  auto it_def_p = g_manifest_config_defaults.find(plugin_name);
  if (it_def_p != g_manifest_config_defaults.end()) {
    auto it_def_k = it_def_p->second.find(key);
    if (it_def_k != it_def_p->second.end()) return it_def_k->second;
  }

  return default_val;
}

bool ConfigHas(const std::string &plugin_name, const std::string &key, RedactorWindow *win)
{
  if (plugin_name.empty() || key.empty()) return false;
  EnsureConfigLoaded(plugin_name, win);

  auto it_p = g_config_cache.find(plugin_name);
  if (it_p != g_config_cache.end()) {
    if (it_p->second.find(key) != it_p->second.end()) return true;
  }

  auto it_def_p = g_manifest_config_defaults.find(plugin_name);
  if (it_def_p != g_manifest_config_defaults.end()) {
    if (it_def_p->second.find(key) != it_def_p->second.end()) return true;
  }

  return false;
}

bool ConfigSet(const std::string &plugin_name, const std::string &key, const std::string &value, RedactorWindow *win)
{
  if (!ValidConfigKey(key)) {
    Doctor::LogWarning("config: invalid key '%s' from plugin '%s'", key.c_str(), plugin_name.c_str());
    return false;
  }
  if (!ValidStorageName(plugin_name)) {
    Doctor::LogWarning("config: invalid plugin name '%s'", plugin_name.c_str());
    return false;
  }

  EnsureConfigLoaded(plugin_name, win);
  g_config_cache[plugin_name][key] = value;

  std::string path = ConfigPath(plugin_name, win);
  if (!path.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    if (!ec) {
      std::string toml = "# Configuration for " + plugin_name + "\n";
      std::vector<std::pair<std::string, std::string>> items(g_config_cache[plugin_name].begin(), g_config_cache[plugin_name].end());
      std::sort(items.begin(), items.end());
      for (const auto &item : items) {
        toml += item.first + " = \"" + TomlEscape(item.second) + "\"\n";
      }
      std::vector<U8> bytes(toml.begin(), toml.end());
      FS::WriteRawFile(path, bytes);
    }
  }

  NotifyConfigChanged(plugin_name, key, value);
  return true;
}

void Umka_ConfigGet(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  const char *key = ParamStr(params, 0);
  const char *def = ParamStr(params, 1);
  std::string val = ScriptHost::ConfigGet(plugin_name, key ? key : "", def ? def : "", g_call.active_window);
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, val.c_str());
}

void Umka_ConfigSet(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  const char *key = ParamStr(params, 0);
  const char *val = ParamStr(params, 1);
  bool ok = ScriptHost::ConfigSet(plugin_name, key ? key : "", val ? val : "", g_call.active_window);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_ConfigHas(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  std::string plugin_name = runner ? runner->plugin_name : "";
  const char *key = ParamStr(params, 0);
  bool ok = ScriptHost::ConfigHas(plugin_name, key ? key : "", g_call.active_window);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterConfigModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("config.um",
      "fn __config_get*(key: str, defaultVal: str): str\n"
      "fn __config_set*(key: str, value: str): bool\n"
      "fn __config_has*(key: str): bool\n"
      "fn get*(key: str, defaultVal: str): str {\n"
      "  return __config_get(key, defaultVal)\n"
      "}\n"
      "fn set*(key: str, value: str): bool {\n"
      "  return __config_set(key, value)\n"
      "}\n"
      "fn has*(key: str): bool {\n"
      "  return __config_has(key)\n"
      "}\n"
      "fn getBool*(key: str, defaultVal: bool): bool {\n"
      "  v := get(key, \"\")\n"
      "  if v == \"\" { return defaultVal }\n"
      "  return v == \"true\" || v == \"1\"\n"
      "}\n"
      "fn setBool*(key: str, value: bool): bool {\n"
      "  if value { return set(key, \"true\") }\n"
      "  return set(key, \"false\")\n"
      "}\n");
  ok = runner.AddFunc("__config_get", &Umka_ConfigGet) && ok;
  ok = runner.AddFunc("__config_set", &Umka_ConfigSet) && ok;
  ok = runner.AddFunc("__config_has", &Umka_ConfigHas) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

// tasks.um
void Umka_TasksPermitted(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  TaskHost *host = ScriptHost::GetTaskHost();
  bool ok = runner && host && host->Permitted(*runner);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_TasksSpawn(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  TaskHost *host = ScriptHost::GetTaskHost();
  if (!runner || !host || !host->Permitted(*runner)) {
    umkaGetResult(params, result)->intVal = 0;
    return;
  }

  const char *cmd = ParamStr(params, 0);
  typedef UmkaDynArray(const char *) StrArray;
  StrArray *array = (StrArray *)umkaGetParam(params, 1);
  const char *cwd = ParamStr(params, 2);

  ScriptTaskSpec spec;
  spec.command = cmd ? cmd : "";
  if (array && array->data) {
    int count = umkaGetDynArrayLen(array);
    for (int i = 0; i < count; ++i) {
      if (array->data[i]) spec.args.push_back(array->data[i]);
    }
  }
  spec.cwd = cwd ? cwd : "";

  int id = host->Submit(runner, g_call.active_window, MakeScriptTaskRequest(std::move(spec)));
  umkaGetResult(params, result)->intVal = id;
}

// spawnWithInput: spawn, and what the program reads on stdin.
void Umka_TasksSpawnInput(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  TaskHost *host = ScriptHost::GetTaskHost();
  if (!runner || !host || !host->Permitted(*runner)) {
    umkaGetResult(params, result)->intVal = 0;
    return;
  }

  const char *cmd = ParamStr(params, 0);
  typedef UmkaDynArray(const char *) StrArray;
  StrArray *array = (StrArray *)umkaGetParam(params, 1);
  const char *cwd = ParamStr(params, 2);
  const char *input = ParamStr(params, 3);
  long long timeout_ms = umkaGetParam(params, 4)->intVal;

  ScriptTaskSpec spec;
  spec.command = cmd ? cmd : "";
  if (array && array->data) {
    int count = umkaGetDynArrayLen(array);
    for (int i = 0; i < count; ++i) {
      if (array->data[i]) spec.args.push_back(array->data[i]);
    }
  }
  spec.cwd = cwd ? cwd : "";
  spec.input = input ? input : "";
  spec.timeout_ms = timeout_ms;

  int id = host->Submit(runner, g_call.active_window, MakeScriptTaskRequest(std::move(spec)));
  umkaGetResult(params, result)->intVal = id;
}

void Umka_TasksCancel(UmkaStackSlot *params, UmkaStackSlot *result)
{
  TaskHost *host = ScriptHost::GetTaskHost();
  int task_id = (int)umkaGetParam(params, 0)->intVal;
  bool ok = host && host->Cancel(task_id);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_TasksIsRunning(UmkaStackSlot *params, UmkaStackSlot *result)
{
  TaskHost *host = ScriptHost::GetTaskHost();
  int task_id = (int)umkaGetParam(params, 0)->intVal;
  bool ok = host && host->IsRunning(task_id);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterTasksModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("tasks.um",
      "fn __tasks_permitted*(): bool\n"
      "fn __tasks_spawn*(command: str, args: []str, cwd: str): int\n"
      "fn __tasks_spawn_input*(command: str, args: []str, cwd: str, input: str, timeoutMs: int): int\n"
      "fn __tasks_cancel*(taskId: int): bool\n"
      "fn __tasks_is_running*(taskId: int): bool\n"
      "fn permitted*(): bool {\n"
      "  return __tasks_permitted()\n"
      "}\n"
      "fn spawn*(command: str, args: []str, cwd: str): int {\n"
      "  return __tasks_spawn(command, args, cwd)\n"
      "}\n"
      "fn spawnWithInput*(command: str, args: []str, cwd: str, input: str, timeoutMs: int): int {\n"
      "  return __tasks_spawn_input(command, args, cwd, input, timeoutMs)\n"
      "}\n"
      "fn cancel*(taskId: int): bool {\n"
      "  return __tasks_cancel(taskId)\n"
      "}\n"
      "fn isRunning*(taskId: int): bool {\n"
      "  return __tasks_is_running(taskId)\n"
      "}\n");
  ok = runner.AddFunc("__tasks_permitted", &Umka_TasksPermitted) && ok;
  ok = runner.AddFunc("__tasks_spawn", &Umka_TasksSpawn) && ok;
  ok = runner.AddFunc("__tasks_spawn_input", &Umka_TasksSpawnInput) && ok;
  ok = runner.AddFunc("__tasks_cancel", &Umka_TasksCancel) && ok;
  ok = runner.AddFunc("__tasks_is_running", &Umka_TasksIsRunning) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

// panel.um. The render function builds a widget tree with ui.um and hands its
// root to setRoot. The tree is copied, and each button in it is wired to queue a
// click; the queue is drained by ExtHost::PumpPanelEvents, never run from inside a
// draw, so a click can't replace the tree it came from.
std::vector<PanelEvent> g_panel_events;

void WireClicks(DeclarativeWidget &w, const std::string &panel, int depth = 0)
{
  if (depth >= DeclarativeUiRenderer::MAX_NESTING_DEPTH) return;
  if (w.kind == WidgetKind::BUTTON) {
    auto original_on_click = std::move(w.on_click);
    w.on_click = [panel, original_on_click = std::move(original_on_click)](const std::string &id, const std::string &arg) {
      if (original_on_click) original_on_click(id, arg);
      g_panel_events.push_back({panel, id});
    };
  }
  for (DeclarativeWidget &child : w.children) WireClicks(child, panel, depth + 1);
}

bool SetRootOfCurrentPanel(int handle)
{
  bool ok = ValidHandle(handle) && !g_call.current_panel.empty();
  if (ok) {
    DeclarativeWidget root = g_call.widget_arena[handle];
    WireClicks(root, g_call.current_panel);
    g_call.panel_root = std::move(root);
    g_call.have_panel_root = true;
  }
  return ok;
}

void Umka_SetRoot(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = SetRootOfCurrentPanel((int)umkaGetParam(params, 0)->intVal) ? 1 : 0;
}

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterCommandsModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("commands.um",
    "fn logMessage*(message: str)\n"
    "fn notifyInfo*(title: str, message: str)\n"
    "fn notifyWarning*(title: str, message: str)\n"
    "fn notifyError*(title: str, message: str)\n");

  ok = runner.AddFunc("logMessage", &Umka_Log) && ok;
  ok = runner.AddFunc("notifyInfo", &Umka_NotifyInfo) && ok;
  ok = runner.AddFunc("notifyWarning", &Umka_NotifyWarning) && ok;
  ok = runner.AddFunc("notifyError", &Umka_NotifyError) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

void Umka_OpenFile(UmkaStackSlot *params, UmkaStackSlot */*result*/)
{
  if (g_call.active_window && g_call.open_file_fn) {
    g_call.open_file_fn(g_call.active_window, ParamStr(params, 0));
  }
}

void Umka_NewBuffer(UmkaStackSlot *params, UmkaStackSlot */*result*/)
{
  if (g_call.active_window && g_call.new_buffer_fn) {
    g_call.new_buffer_fn(g_call.active_window, ParamStr(params, 0));
  }
}

void Umka_OpenDiff(UmkaStackSlot *params, UmkaStackSlot */*result*/)
{
  if (g_call.active_window && g_open_diff_fn) {
    g_open_diff_fn(g_call.active_window, ParamStr(params, 0), ParamStr(params, 1));
  }
}

void Umka_OpenTable(UmkaStackSlot *params, UmkaStackSlot *result)
{
  bool ok = ScriptHost::RequestOpenTable(ParamStr(params, 0), ParamStr(params, 1));
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterEditorModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("editor.um",
    "fn getText*(): str\n"
    "fn getLineCount*(): int\n"
    "fn getLine*(line: int): str\n"
    "fn getCursorLine*(): int\n"
    "fn getCursorCol*(): int\n"
    "fn hasSelection*(): bool\n"
    "fn getSelectionText*(): str\n"
    "fn insertText*(line: int, col: int, text: str): bool\n"
    "fn remove*(fromLine: int, fromCol: int, toLine: int, toCol: int): bool\n"
    "fn replaceSelection*(text: str): bool\n"
    "fn openFile*(path: str)\n"
    "fn newBuffer*(content: str)\n"
    "fn openTable*(title: str, csv: str): bool\n"
    "fn openDiff*(title: str, patch: str)\n"
    "fn getFilePath*(): str\n"
    "fn getLanguage*(): str\n"
    "fn isDirty*(): bool\n"
    "fn save*(): bool\n"
    "fn setCursor*(line: int, col: int): bool\n"
    "fn setSelection*(fromLine: int, fromCol: int, toLine: int, toCol: int): bool\n");

  ok = runner.AddFunc("getText", &Umka_GetText) && ok;
  ok = runner.AddFunc("getLineCount", &Umka_GetLineCount) && ok;
  ok = runner.AddFunc("getLine", &Umka_GetLine) && ok;
  ok = runner.AddFunc("getCursorLine", &Umka_GetCursorLine) && ok;
  ok = runner.AddFunc("getCursorCol", &Umka_GetCursorCol) && ok;
  ok = runner.AddFunc("hasSelection", &Umka_HasSelection) && ok;
  ok = runner.AddFunc("getSelectionText", &Umka_GetSelectionText) && ok;
  ok = runner.AddFunc("insertText", &Umka_InsertText) && ok;
  ok = runner.AddFunc("remove", &Umka_Remove) && ok;
  ok = runner.AddFunc("replaceSelection", &Umka_ReplaceSelection) && ok;
  ok = runner.AddFunc("openFile", &Umka_OpenFile) && ok;
  ok = runner.AddFunc("newBuffer", &Umka_NewBuffer) && ok;
  ok = runner.AddFunc("openTable", &Umka_OpenTable) && ok;
  ok = runner.AddFunc("openDiff", &Umka_OpenDiff) && ok;
  ok = runner.AddFunc("getFilePath", &Umka_GetFilePath) && ok;
  ok = runner.AddFunc("getLanguage", &Umka_GetLanguage) && ok;
  ok = runner.AddFunc("isDirty", &Umka_IsDirty) && ok;
  ok = runner.AddFunc("save", &Umka_Save) && ok;
  ok = runner.AddFunc("setCursor", &Umka_SetCursor) && ok;
  ok = runner.AddFunc("setSelection", &Umka_SetSelection) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

void SetActiveEditor(Buffer *buffer,
    std::function<BufferCurs()> get_cursor_a,
    std::function<BufferCurs()> get_cursor_b,
    std::function<void(std::vector<BufferEdit>)> apply_edits,
    std::function<std::string()> get_file_path,
    std::function<std::string()> get_language,
    std::function<bool()> is_dirty,
    std::function<bool()> save,
    std::function<void(BufferCurs, BufferCurs)> set_selection)
{
  g_call.active_buffer = buffer;
  g_call.get_cursor_a = std::move(get_cursor_a);
  g_call.get_cursor_b = std::move(get_cursor_b);
  g_call.apply_edits = std::move(apply_edits);
  g_call.get_file_path = std::move(get_file_path);
  g_call.get_language = std::move(get_language);
  g_call.is_dirty = std::move(is_dirty);
  g_call.save_editor = std::move(save);
  g_call.set_selection = std::move(set_selection);
}


void Umka_GetZoom(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *target = ParamStr(params, 0);
  double zoom = (g_call.active_window && g_call.get_zoom_fn) ? g_call.get_zoom_fn(g_call.active_window, target) : 1.0;
  umkaGetResult(params, result)->realVal = zoom;
}

void Umka_SetZoom(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *target = ParamStr(params, 0);
  double factor = umkaGetParam(params, 1)->realVal;
  bool ok = (g_call.active_window && g_call.set_zoom_fn) ? g_call.set_zoom_fn(g_call.active_window, target, factor) : false;
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_ZoomIn(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *target = ParamStr(params, 0);
  bool ok = false;
  if (g_call.active_window && g_call.get_zoom_fn && g_call.set_zoom_fn) {
    double z = g_call.get_zoom_fn(g_call.active_window, target);
    ok = g_call.set_zoom_fn(g_call.active_window, target, z + 0.1);
  }
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_ZoomOut(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *target = ParamStr(params, 0);
  bool ok = false;
  if (g_call.active_window && g_call.get_zoom_fn && g_call.set_zoom_fn) {
    double z = g_call.get_zoom_fn(g_call.active_window, target);
    ok = g_call.set_zoom_fn(g_call.active_window, target, z - 0.1);
  }
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_ZoomReset(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *target = ParamStr(params, 0);
  bool ok = (g_call.active_window && g_call.set_zoom_fn) ? g_call.set_zoom_fn(g_call.active_window, target, 1.0) : false;
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_GetInputText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  const char *id = ParamStr(params, 0);
  std::string text = ScriptHost::GetDeclarativeInputText(id ? id : "");
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, text.c_str());
}

void Umka_SetInputText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  const char *id = ParamStr(params, 0);
  const char *text = ParamStr(params, 1);
  bool ok = ScriptHost::SetDeclarativeInputText(id ? id : "", text ? text : "");
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterUiModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("ui.um",
    "fn newText*(content: str): int\n"
    "fn newMarkdown*(source: str): int\n"
    "fn newButton*(id: str, label: str): int\n"
    "fn newTextInput*(id: str, placeholder: str, value: str): int\n"
    "fn getInputText*(id: str): str\n"
    "fn setInputText*(id: str, value: str): bool\n"
    "fn newGap*(width: real, height: real): int\n"
    "fn newSpacer*(): int\n"
    "fn newRow*(): int\n"
    "fn newColumn*(): int\n"
    "fn newModal*(id: str): int\n"
    "fn addChild*(parent: int, child: int)\n"
    "fn showModal*(modal: int, onResult: str): bool\n"
    "fn closeModal*()\n"
    "fn getZoom*(target: str): real\n"
    "fn setZoom*(target: str, factor: real): bool\n"
    "fn zoomIn*(target: str): bool\n"
    "fn zoomOut*(target: str): bool\n"
    "fn zoomReset*(target: str): bool\n");

  ok = runner.AddFunc("newText", &Umka_NewText) && ok;
  ok = runner.AddFunc("newMarkdown", &Umka_NewMarkdown) && ok;
  ok = runner.AddFunc("newButton", &Umka_NewButton) && ok;
  ok = runner.AddFunc("newTextInput", &Umka_NewTextInput) && ok;
  ok = runner.AddFunc("getInputText", &Umka_GetInputText) && ok;
  ok = runner.AddFunc("setInputText", &Umka_SetInputText) && ok;
  ok = runner.AddFunc("newGap", &Umka_NewGap) && ok;
  ok = runner.AddFunc("newSpacer", &Umka_NewSpacer) && ok;
  ok = runner.AddFunc("newRow", &Umka_NewRow) && ok;
  ok = runner.AddFunc("newColumn", &Umka_NewColumn) && ok;
  ok = runner.AddFunc("newModal", &Umka_NewModal) && ok;
  ok = runner.AddFunc("addChild", &Umka_AddChild) && ok;
  ok = runner.AddFunc("showModal", &Umka_ShowModal) && ok;
  ok = runner.AddFunc("closeModal", &Umka_CloseModal) && ok;
  ok = runner.AddFunc("getZoom", &Umka_GetZoom) && ok;
  ok = runner.AddFunc("setZoom", &Umka_SetZoom) && ok;
  ok = runner.AddFunc("zoomIn", &Umka_ZoomIn) && ok;
  ok = runner.AddFunc("zoomOut", &Umka_ZoomOut) && ok;
  ok = runner.AddFunc("zoomReset", &Umka_ZoomReset) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterStorageModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("storage.um",
      "fn readText*(key: str): str\n"
      "fn writeText*(key: str, text: str): bool\n"
      "fn deleteKey*(key: str): bool\n"
      "fn listKeys*(): []str\n"
      "fn hasKey*(key: str): bool\n"
      "fn get*(key: str, defaultVal: str): str {\n"
      "  if !hasKey(key) { return defaultVal }\n"
      "  return readText(key)\n"
      "}\n"
      "fn set*(key: str, val: str): bool {\n"
      "  return writeText(key, val)\n"
      "}\n"
      "fn remove*(key: str): bool {\n"
      "  return deleteKey(key)\n"
      "}\n");
  ok = runner.AddFunc("readText", &Umka_ReadText) && ok;
  ok = runner.AddFunc("writeText", &Umka_WriteText) && ok;
  ok = runner.AddFunc("deleteKey", &Umka_DeleteKey) && ok;
  ok = runner.AddFunc("listKeys", &Umka_StorageListKeys) && ok;
  ok = runner.AddFunc("hasKey", &Umka_HasKey) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

void SetCourseDirs(std::string bundled_dir, std::string install_dir)
{
  g_course_bundled_dir = std::move(bundled_dir);
  g_course_install_dir = std::move(install_dir);
}

void SetOpenFolderFn(std::function<void(RedactorWindow *, const std::string &)> open_folder)
{
  g_open_folder_fn = std::move(open_folder);
}

void SetProjectRootFn(std::function<std::string(RedactorWindow *)> root_of)
{
  g_project_root_fn = std::move(root_of);
}

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterPanelModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("panel.um", "fn setRoot*(root: int): bool\n");
  ok = runner.AddFunc("setRoot", &Umka_SetRoot) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterWorkspaceModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("workspace.um",
    "fn getRoot*(): str\n"
    "fn getActiveFile*(): str\n"
    "fn getOpenFiles*(): []str\n"
    "fn findFiles*(pattern: str): []str\n"
    "fn __workspace_read_text*(path: str): str\n"
    "fn __workspace_install_course*(name: str): str\n"
    "fn __workspace_open_folder*(path: str): bool\n"
    "fn readText*(path: str): str { return __workspace_read_text(path) }\n"
    "fn installCourse*(name: str): str { return __workspace_install_course(name) }\n"
    "fn openFolder*(path: str): bool { return __workspace_open_folder(path) }\n");
  ok = runner.AddFunc("__workspace_read_text", &Umka_WorkspaceReadText) && ok;
  ok = runner.AddFunc("__workspace_install_course", &Umka_WorkspaceInstallCourse) && ok;
  ok = runner.AddFunc("__workspace_open_folder", &Umka_WorkspaceOpenFolder) && ok;
  ok = runner.AddFunc("getRoot", &Umka_WorkspaceGetRoot) && ok;
  ok = runner.AddFunc("getActiveFile", &Umka_WorkspaceGetActiveFile) && ok;
  ok = runner.AddFunc("getOpenFiles", &Umka_WorkspaceGetOpenFiles) && ok;
  ok = runner.AddFunc("findFiles", &Umka_WorkspaceFindFiles) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterWindowModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("window.um",
    "type QuickPickItem* = struct {\n"
    "  id: str\n"
    "  label: str\n"
    "  description: str\n"
    "}\n\n"
    "fn setStatusBarItem*(id: str, text: str): bool\n"
    "fn setStatusBarButton*(id: str, text: str, commandId: str): bool\n"
    "fn getStatusBarItem*(id: str): str\n"
    "fn removeStatusBarItem*(id: str): bool\n"
    "fn getWidth*(): int\n"
    "fn getHeight*(): int\n"
    "fn isFocused*(): bool\n"
    "fn showActionPrompt*(title: str, message: str, actions: []str, onResult: str): bool\n"
    "fn showQuickPick*(items: []str, placeholder: str, onResult: str): bool\n"
    "fn showQuickPickItems*(items: []QuickPickItem, placeholder: str, onResult: str): bool\n");
  ok = runner.AddFunc("setStatusBarItem", &Umka_WindowSetStatusBarItem) && ok;
  ok = runner.AddFunc("setStatusBarButton", &Umka_WindowSetStatusBarButton) && ok;
  ok = runner.AddFunc("getStatusBarItem", &Umka_WindowGetStatusBarItem) && ok;
  ok = runner.AddFunc("removeStatusBarItem", &Umka_WindowRemoveStatusBarItem) && ok;
  ok = runner.AddFunc("getWidth", &Umka_WindowGetWidth) && ok;
  ok = runner.AddFunc("getHeight", &Umka_WindowGetHeight) && ok;
  ok = runner.AddFunc("isFocused", &Umka_WindowIsFocused) && ok;
  ok = runner.AddFunc("showActionPrompt", &Umka_WindowShowActionPrompt) && ok;
  ok = runner.AddFunc("showQuickPick", &Umka_WindowShowQuickPick) && ok;
  ok = runner.AddFunc("showQuickPickItems", &Umka_WindowShowQuickPickItems) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterDiagnosticsModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("diagnostics.um",
    "type DiagnosticSeverity* = enum {\n"
    "  ERROR = 1;\n"
    "  WARNING = 2;\n"
    "  INFO = 3;\n"
    "  HINT = 4;\n"
    "}\n\n"
    "type Diagnostic* = struct {\n"
    "  startLine: int\n"
    "  startCol: int\n"
    "  endLine: int\n"
    "  endCol: int\n"
    "  message: str\n"
    "  severity: DiagnosticSeverity\n"
    "  source: str\n"
    "  code: str\n"
    "}\n\n"
    "fn set*(filePath: str, collectionId: str, diags: []Diagnostic): bool\n"
    "fn clear*(filePath: str, collectionId: str): bool\n"
    "fn clearAll*(): bool\n"
    "fn get*(filePath: str, collectionId: str): []Diagnostic\n"
    "fn getAll*(filePath: str): []Diagnostic\n");
  ok = runner.AddFunc("set", &Umka_DiagnosticsSet) && ok;
  ok = runner.AddFunc("clear", &Umka_DiagnosticsClear) && ok;
  ok = runner.AddFunc("clearAll", &Umka_DiagnosticsClearAll) && ok;
  ok = runner.AddFunc("get", &Umka_DiagnosticsGet) && ok;
  ok = runner.AddFunc("getAll", &Umka_DiagnosticsGetAll) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterDecorationsModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("decorations.um",
    "type DecorationKind* = enum {\n"
    "  LineBackground = 1;\n"
    "  GutterIcon = 2;\n"
    "  EolText = 3;\n"
    "  InlayHint = 4;\n"
    "}\n\n"
    "type Decoration* = struct {\n"
    "  line: int\n"
    "  column: int\n"
    "  kind: int\n"
    "  text: str\n"
    "  color: uint\n"
    "  background: uint\n"
    "}\n\n"
    "fn __deco_permitted*(): bool\n"
    "fn __deco_set*(filePath: str, collectionId: str, decs: []Decoration): bool\n"
    "fn __deco_clear*(filePath: str, collectionId: str): bool\n"
    "fn __deco_clearAll*(): bool\n"
    "fn __deco_get*(filePath: str, collectionId: str): []Decoration\n"
    "fn __deco_getAll*(filePath: str): []Decoration\n"
    "fn __deco_setLineBackground*(filePath: str, collectionId: str, line: int, color: uint): bool\n"
    "fn __deco_setGutterIcon*(filePath: str, collectionId: str, line: int, icon: str, color: uint): bool\n"
    "fn __deco_setEolText*(filePath: str, collectionId: str, line: int, text: str, color: uint): bool\n"
    "fn __deco_setInlayHint*(filePath: str, collectionId: str, line: int, column: int, text: str, color: uint, background: uint): bool\n\n"
    "fn permitted*(): bool { return __deco_permitted() }\n"
    "fn set*(filePath: str, collectionId: str, decs: []Decoration): bool { return __deco_set(filePath, collectionId, decs) }\n"
    "fn clear*(filePath: str, collectionId: str): bool { return __deco_clear(filePath, collectionId) }\n"
    "fn clearAll*(): bool { return __deco_clearAll() }\n"
    "fn get*(filePath: str, collectionId: str): []Decoration { return __deco_get(filePath, collectionId) }\n"
    "fn getAll*(filePath: str): []Decoration { return __deco_getAll(filePath) }\n"
    "fn setLineBackground*(filePath: str, collectionId: str, line: int, color: uint): bool { return __deco_setLineBackground(filePath, collectionId, line, color) }\n"
    "fn setGutterIcon*(filePath: str, collectionId: str, line: int, icon: str, color: uint): bool { return __deco_setGutterIcon(filePath, collectionId, line, icon, color) }\n"
    "fn setEolText*(filePath: str, collectionId: str, line: int, text: str, color: uint): bool { return __deco_setEolText(filePath, collectionId, line, text, color) }\n"
    "fn setInlayHint*(filePath: str, collectionId: str, line: int, column: int, text: str, color: uint, background: uint): bool { return __deco_setInlayHint(filePath, collectionId, line, column, text, color, background) }\n");

  ok = runner.AddFunc("__deco_permitted", &Umka_DecorationsPermitted) && ok;
  ok = runner.AddFunc("__deco_set", &Umka_DecorationsSet) && ok;
  ok = runner.AddFunc("__deco_clear", &Umka_DecorationsClear) && ok;
  ok = runner.AddFunc("__deco_clearAll", &Umka_DecorationsClearAll) && ok;
  ok = runner.AddFunc("__deco_get", &Umka_DecorationsGet) && ok;
  ok = runner.AddFunc("__deco_getAll", &Umka_DecorationsGetAll) && ok;
  ok = runner.AddFunc("__deco_setLineBackground", &Umka_DecorationsSetLineBackground) && ok;
  ok = runner.AddFunc("__deco_setGutterIcon", &Umka_DecorationsSetGutterIcon) && ok;
  ok = runner.AddFunc("__deco_setEolText", &Umka_DecorationsSetEolText) && ok;
  ok = runner.AddFunc("__deco_setInlayHint", &Umka_DecorationsSetInlayHint) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace ScriptHost {

void Umka_EventsPermitted(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = 1;
}

void Umka_EventsGetLastPath(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::string p = ScriptHost::GetLastDocumentEvent().path;
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, p.c_str());
}

void Umka_EventsGetLastKind(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int k = (int)ScriptHost::GetLastDocumentEvent().kind;
  umkaGetResult(params, result)->intVal = k;
}

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterEventsModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("events.um",
    "type DocumentEventKind* = enum {\n"
    "  DidOpen = 1;\n"
    "  DidChange = 2;\n"
    "  DidSave = 3;\n"
    "  DidChangeActive = 4;\n"
    "}\n\n"
    "type DocumentEvent* = struct {\n"
    "  kind: int\n"
    "  path: str\n"
    "}\n\n"
    "fn __events_permitted(): bool\n"
    "fn __events_getLastPath(): str\n"
    "fn __events_getLastKind(): int\n\n"
    "fn permitted*(): bool { return __events_permitted() }\n"
    "fn getLastPath*(): str { return __events_getLastPath() }\n"
    "fn getLastKind*(): int { return __events_getLastKind() }\n"
    "fn getLastEvent*(): DocumentEvent {\n"
    "  return DocumentEvent{kind: getLastKind(), path: getLastPath()}\n"
    "}\n");

  ok = runner.AddFunc("__events_permitted", &Umka_EventsPermitted) && ok;
  ok = runner.AddFunc("__events_getLastPath", &Umka_EventsGetLastPath) && ok;
  ok = runner.AddFunc("__events_getLastKind", &Umka_EventsGetLastKind) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace UmkaHostApi {
const char *SqliteModuleSource()
{
  return
    "type ColumnDef* = struct {\n"
    "  name: str\n"
    "  typeName: str\n"
    "  notNull: int\n"
    "  defaultVal: str\n"
    "  isPk: int\n"
    "}\n\n"
    "type QueryResult* = struct {\n"
    "  csv: str\n"
    "  columns: int\n"
    "  rows: int\n"
    "  error: str\n"
    "}\n\n"
    "type ExecResult* = struct {\n"
    "  success: bool\n"
    "  rowsAffected: int\n"
    "  lastInsertRowId: int\n"
    "  error: str\n"
    "}\n\n"
    "fn __sqlite_permitted(): bool\n"
    "fn __sqlite_open(path: str, err: ^str): int\n"
    "fn __sqlite_close(handle: int): bool\n"
    "fn __sqlite_isOpen(handle: int): bool\n"
    "fn __sqlite_lastError(handle: int): str\n"
    "fn __sqlite_execute(handle: int, sql: str, rows: ^int, lastId: ^int, err: ^str): bool\n"
    "fn __sqlite_query(handle: int, sql: str, cols: ^int, rows: ^int, err: ^str): str\n"
    "fn __sqlite_queryJson(handle: int, sql: str, err: ^str): str\n"
    "fn __sqlite_getTables(handle: int): []str\n"
    "fn __sqlite_getTableSchema(handle: int, table: str): str\n"
    "fn __sqlite_getTableColumns(handle: int, table: str): []ColumnDef\n\n"
    "fn permitted*(): bool { return __sqlite_permitted() }\n"
    "fn open*(path: str): int {\n"
    "  var err: str\n"
    "  return __sqlite_open(path, &err)\n"
    "}\n"
    "fn close*(handle: int): bool { return __sqlite_close(handle) }\n"
    "fn isOpen*(handle: int): bool { return __sqlite_isOpen(handle) }\n"
    "fn lastError*(handle: int): str { return __sqlite_lastError(handle) }\n"
    "fn execute*(handle: int, sql: str): ExecResult {\n"
    "  var res: ExecResult\n"
    "  var rows: int\n"
    "  var lastId: int\n"
    "  var err: str\n"
    "  res.success = __sqlite_execute(handle, sql, &rows, &lastId, &err)\n"
    "  res.rowsAffected = rows\n"
    "  res.lastInsertRowId = lastId\n"
    "  res.error = err\n"
    "  return res\n"
    "}\n"
    "fn query*(handle: int, sql: str): QueryResult {\n"
    "  var res: QueryResult\n"
    "  var cols: int\n"
    "  var rows: int\n"
    "  var err: str\n"
    "  res.csv = __sqlite_query(handle, sql, &cols, &rows, &err)\n"
    "  res.columns = cols\n"
    "  res.rows = rows\n"
    "  res.error = err\n"
    "  return res\n"
    "}\n"
    "fn queryCsv*(handle: int, sql: str): str {\n"
    "  res := query(handle, sql)\n"
    "  return res.csv\n"
    "}\n"
    "fn queryJson*(handle: int, sql: str): str {\n"
    "  var err: str\n"
    "  return __sqlite_queryJson(handle, sql, &err)\n"
    "}\n"
    "fn getTables*(handle: int): []str { return __sqlite_getTables(handle) }\n"
    "fn getTableSchema*(handle: int, table: str): str { return __sqlite_getTableSchema(handle, table) }\n"
    "fn getTableColumns*(handle: int, table: str): []ColumnDef { return __sqlite_getTableColumns(handle, table) }\n";
}
} // namespace UmkaHostApi

namespace ScriptHost {

// Whether the calling plugin has the 'sqlite' (or 'database') permission.
// Every function that takes a handle checks it: handles are small numbers,
// and one from another plugin's open() must not reach its database.
static bool SqliteCallerPermitted()
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  return runner && SqliteHostApi::Permitted(*runner);
}

static const char *const kSqlitePermissionDenied = "Permission denied: 'sqlite' or 'database' required";

// The handle argument as the calling plugin may use it: its own handle, or 0
// (never a handle, so it reads as closed) for one another plugin opened.
static int SqliteCallerHandle(UmkaStackSlot *params)
{
  int handle = (int)umkaGetParam(params, 0)->intVal;
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  return runner ? SqliteHostApi::OwnHandle(runner.get(), handle) : 0;
}

void Umka_SqlitePermitted(UmkaStackSlot *params, UmkaStackSlot *result)
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  bool ok = runner && SqliteHostApi::Permitted(*runner);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_SqliteOpen(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  const char *path = ParamStr(params, 0);
  const char **err_ptr = (const char **)umkaGetParam(params, 1)->ptrVal;
  SqliteHostApi::Access access = runner ? SqliteHostApi::Authorize(*runner, g_call.active_window)
                                        : SqliteHostApi::Access::REFUSED;
  if (access != SqliteHostApi::Access::ALLOWED) {
    if (err_ptr) *err_ptr = umkaMakeStr(umka, SqliteHostApi::Refusal(access));
    umkaGetResult(params, result)->intVal = -1;
    return;
  }
  std::string ws = ScriptHost::GetWorkspaceRoot();
  std::string err;
  int handle = SqliteHostApi::Open(runner.get(), path ? path : "", ws, err);
  if (err_ptr && !err.empty()) *err_ptr = umkaMakeStr(umka, err.c_str());
  umkaGetResult(params, result)->intVal = handle;
}

void Umka_SqliteClose(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int handle = SqliteCallerHandle(params);
  bool ok = SqliteCallerPermitted() && SqliteHostApi::Close(handle);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_SqliteIsOpen(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int handle = SqliteCallerHandle(params);
  bool ok = SqliteCallerPermitted() && SqliteHostApi::IsOpen(handle);
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_SqliteLastError(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  int handle = SqliteCallerHandle(params);
  std::string err = SqliteCallerPermitted() ? SqliteHostApi::GetLastError(handle) : kSqlitePermissionDenied;
  umkaGetResult(params, result)->ptrVal = (void*)umkaMakeStr(umka, err.c_str());
}

void Umka_SqliteExecute(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  int handle = SqliteCallerHandle(params);
  const char *sql = ParamStr(params, 1);
  int64_t *rows_ptr = (int64_t *)umkaGetParam(params, 2)->ptrVal;
  int64_t *last_id_ptr = (int64_t *)umkaGetParam(params, 3)->ptrVal;
  const char **err_ptr = (const char **)umkaGetParam(params, 4)->ptrVal;

  if (!runner || !SqliteHostApi::Permitted(*runner)) {
    if (rows_ptr) *rows_ptr = 0;
    if (last_id_ptr) *last_id_ptr = 0;
    if (err_ptr) *err_ptr = umkaMakeStr(umka, kSqlitePermissionDenied);
    umkaGetResult(params, result)->intVal = 0;
    return;
  }

  SqliteExecResult res = SqliteHostApi::Execute(handle, sql ? sql : "");
  if (rows_ptr) *rows_ptr = res.rows_affected;
  if (last_id_ptr) *last_id_ptr = (int64_t)res.last_insert_rowid;
  if (err_ptr) *err_ptr = umkaMakeStr(umka, res.error.c_str());
  umkaGetResult(params, result)->intVal = res.success ? 1 : 0;
}

void Umka_SqliteQuery(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  int handle = SqliteCallerHandle(params);
  const char *sql = ParamStr(params, 1);
  int64_t *cols_ptr = (int64_t *)umkaGetParam(params, 2)->ptrVal;
  int64_t *rows_ptr = (int64_t *)umkaGetParam(params, 3)->ptrVal;
  const char **err_ptr = (const char **)umkaGetParam(params, 4)->ptrVal;

  if (!runner || !SqliteHostApi::Permitted(*runner)) {
    if (cols_ptr) *cols_ptr = 0;
    if (rows_ptr) *rows_ptr = 0;
    if (err_ptr) *err_ptr = umkaMakeStr(umka, kSqlitePermissionDenied);
    umkaGetResult(params, result)->ptrVal = (void*)umkaMakeStr(umka, "");
    return;
  }

  std::string err;
  int rows = 0;
  int cols = 0;
  std::string csv = SqliteHostApi::QueryCsv(handle, sql ? sql : "", err, rows, cols);
  if (cols_ptr) *cols_ptr = (int64_t)cols;
  if (rows_ptr) *rows_ptr = (int64_t)rows;
  if (err_ptr && !err.empty()) *err_ptr = umkaMakeStr(umka, err.c_str());
  umkaGetResult(params, result)->ptrVal = (void*)umkaMakeStr(umka, csv.c_str());
}

void Umka_SqliteQueryJson(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  int handle = SqliteCallerHandle(params);
  const char *sql = ParamStr(params, 1);
  const char **err_ptr = (const char **)umkaGetParam(params, 2)->ptrVal;

  if (!runner || !SqliteHostApi::Permitted(*runner)) {
    if (err_ptr) *err_ptr = umkaMakeStr(umka, kSqlitePermissionDenied);
    umkaGetResult(params, result)->ptrVal = (void*)umkaMakeStr(umka, "[]");
    return;
  }

  std::string err;
  std::string json = SqliteHostApi::QueryJson(handle, sql ? sql : "", err);
  if (err_ptr && !err.empty()) *err_ptr = umkaMakeStr(umka, err.c_str());
  umkaGetResult(params, result)->ptrVal = (void*)umkaMakeStr(umka, json.c_str());
}

void Umka_SqliteGetTables(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  int handle = SqliteCallerHandle(params);
  std::vector<std::string> tbls;
  if (SqliteCallerPermitted()) tbls = SqliteHostApi::GetTables(handle);
  typedef UmkaDynArray(const char *) StrArray;
  StrArray *array = (StrArray *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *arrayType = umkaGetResultType(params, result);
  umkaMakeDynArray(umka, array, arrayType, (int)tbls.size());
  for (size_t i = 0; i < tbls.size(); ++i) {
    array->data[i] = umkaMakeStr(umka, tbls[i].c_str());
  }
}

void Umka_SqliteGetTableSchema(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  int handle = SqliteCallerHandle(params);
  const char *table = ParamStr(params, 1);
  std::string ddl;
  if (SqliteCallerPermitted()) ddl = SqliteHostApi::GetTableSchema(handle, table ? table : "");
  umkaGetResult(params, result)->ptrVal = (void*)umkaMakeStr(umka, ddl.c_str());
}

struct UmkaSqliteColumnDef {
  const char *name;
  const char *typeName;
  int64_t notNull;
  const char *defaultVal;
  int64_t isPk;
};

void Umka_SqliteGetTableColumns(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  int handle = SqliteCallerHandle(params);
  const char *table = ParamStr(params, 1);
  std::vector<SqliteColumnDef> cols;
  if (SqliteCallerPermitted()) cols = SqliteHostApi::GetTableColumns(handle, table ? table : "");
  typedef UmkaDynArray(UmkaSqliteColumnDef) ColArray;
  ColArray *array = (ColArray *)umkaGetResult(params, result)->ptrVal;
  const UmkaType *arrayType = umkaGetResultType(params, result);
  umkaMakeDynArray(umka, array, arrayType, (int)cols.size());
  for (size_t i = 0; i < cols.size(); ++i) {
    array->data[i].name = umkaMakeStr(umka, cols[i].name.c_str());
    array->data[i].typeName = umkaMakeStr(umka, cols[i].type.c_str());
    array->data[i].notNull = cols[i].not_null ? 1 : 0;
    array->data[i].defaultVal = umkaMakeStr(umka, cols[i].default_val.c_str());
    array->data[i].isPk = cols[i].is_pk ? 1 : 0;
  }
}

} // namespace ScriptHost

namespace UmkaHostApi {
bool RegisterSqliteModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("sqlite.um", SqliteModuleSource());
  ok = runner.AddFunc("__sqlite_permitted", &Umka_SqlitePermitted) && ok;
  ok = runner.AddFunc("__sqlite_open", &Umka_SqliteOpen) && ok;
  ok = runner.AddFunc("__sqlite_close", &Umka_SqliteClose) && ok;
  ok = runner.AddFunc("__sqlite_isOpen", &Umka_SqliteIsOpen) && ok;
  ok = runner.AddFunc("__sqlite_lastError", &Umka_SqliteLastError) && ok;
  ok = runner.AddFunc("__sqlite_execute", &Umka_SqliteExecute) && ok;
  ok = runner.AddFunc("__sqlite_query", &Umka_SqliteQuery) && ok;
  ok = runner.AddFunc("__sqlite_queryJson", &Umka_SqliteQueryJson) && ok;
  ok = runner.AddFunc("__sqlite_getTables", &Umka_SqliteGetTables) && ok;
  ok = runner.AddFunc("__sqlite_getTableSchema", &Umka_SqliteGetTableSchema) && ok;
  ok = runner.AddFunc("__sqlite_getTableColumns", &Umka_SqliteGetTableColumns) && ok;
  return ok;
}
} // namespace UmkaHostApi

namespace UmkaHostApi {

bool RegisterAllHostModules(UmkaRunner &runner)
{
  return RegisterCommandsModule(runner) &&
         RegisterEditorModule(runner) &&
         RegisterUiModule(runner) &&
         RegisterGithubModule(runner) &&
         RegisterGitModule(runner) &&
         RegisterStorageModule(runner) &&
         RegisterConfigModule(runner) &&
         RegisterTasksModule(runner) &&
         RegisterJsonModule(runner) &&
         RegisterRegexModule(runner) &&
         RegisterPanelModule(runner) &&
         RegisterWorkspaceModule(runner) &&
         RegisterWindowModule(runner) &&
         RegisterDiagnosticsModule(runner) &&
         RegisterDecorationsModule(runner) &&
         RegisterEventsModule(runner) &&
         RegisterSqliteModule(runner);
}

} // namespace UmkaHostApi

namespace ScriptHost {

void SetActiveWindow(RedactorWindow *window,
    std::function<void(RedactorWindow *, DeclarativeWidget, WeakRef<UmkaRunner>, std::string)> show_modal,
    std::function<void(RedactorWindow *)> close_modal,
    std::function<void(RedactorWindow *, std::string)> open_file,
    std::function<void(RedactorWindow *, std::string)> new_buffer,
    std::function<double(RedactorWindow *, std::string)> get_zoom,
    std::function<bool(RedactorWindow *, std::string, double)> set_zoom,
    std::function<std::string(RedactorWindow *)> get_project_root,
    std::function<std::vector<std::string>(RedactorWindow *)> get_open_files,
    std::function<std::vector<std::string>(RedactorWindow *, std::string)> find_files,
    std::function<int(RedactorWindow *)> get_width,
    std::function<int(RedactorWindow *)> get_height,
    std::function<bool(RedactorWindow *)> is_focused,
    std::function<void(RedactorWindow *, std::vector<QuickPickItem>, std::string, WeakRef<UmkaRunner>, std::string)> show_quick_pick,
    std::function<void(RedactorWindow *, DeclarativeWidget, std::string, std::string)> show_wasm_modal)
{
  g_call.widget_arena.clear();
  g_call.active_window = window;
  g_call.show_modal_fn = std::move(show_modal);
  g_call.close_modal_fn = std::move(close_modal);
  g_call.open_file_fn = std::move(open_file);
  g_call.new_buffer_fn = std::move(new_buffer);
  g_call.get_zoom_fn = std::move(get_zoom);
  g_call.set_zoom_fn = std::move(set_zoom);
  g_call.get_workspace_root_fn = std::move(get_project_root);
  g_call.get_open_files_fn = std::move(get_open_files);
  g_call.find_files_fn = std::move(find_files);
  g_call.get_window_width_fn = std::move(get_width);
  g_call.get_window_height_fn = std::move(get_height);
  g_call.is_window_focused_fn = std::move(is_focused);
  g_call.show_quick_pick_fn = std::move(show_quick_pick);
  g_call.show_wasm_modal_fn = std::move(show_wasm_modal);
}

void SetActiveRunner(WeakRef<UmkaRunner> runner)
{
  g_call.active_runner = runner;
  if (auto r = runner.Lock()) {
    if (!r->plugin_name.empty()) {
      RegisterUmkaRunner(r->plugin_name, runner);
    }
  }
}

Buffer *GetActiveBuffer() { return g_call.active_buffer; }
BufferCurs GetCursorA() { return CursorA(); }
BufferCurs GetCursorB() { return CursorB(); }
void ApplyEdits(std::vector<BufferEdit> edits) {
  if (g_call.apply_edits) g_call.apply_edits(std::move(edits));
}
std::string GetEditorFilePath() {
  return g_call.get_file_path ? g_call.get_file_path() : "";
}
std::string GetEditorLanguage() {
  return g_call.get_language ? g_call.get_language() : "";
}
bool GetEditorIsDirty() {
  return g_call.is_dirty ? g_call.is_dirty() : false;
}
bool SaveActiveEditor() {
  return g_call.save_editor ? g_call.save_editor() : false;
}
bool SetEditorSelection(BufferCurs a, BufferCurs b) {
  if (!g_call.active_buffer || !g_call.set_selection) return false;
  int total_lines = (int)g_call.active_buffer->lines.size();
  if (total_lines == 0) return false;
  a.line = std::clamp(a.line, 0, total_lines - 1);
  b.line = std::clamp(b.line, 0, total_lines - 1);
  a.column = std::clamp(a.column, 0, (int)g_call.active_buffer->lines[a.line].data.size());
  b.column = std::clamp(b.column, 0, (int)g_call.active_buffer->lines[b.line].data.size());
  g_call.set_selection(a, b);
  return true;
}
RedactorWindow *GetActiveWindow() { return g_call.active_window; }
void CloseActiveModal() {
  if (g_call.active_window && g_call.close_modal_fn) g_call.close_modal_fn(g_call.active_window);
}
bool ShowWasmModal(const std::string &plugin, const DeclarativeWidget &widget, const std::string &on_result) {
  if (!g_call.active_window || !g_call.show_wasm_modal_fn) return false;
  g_call.show_wasm_modal_fn(g_call.active_window, widget, plugin, on_result);
  return true;
}
void RequestOpenFile(const std::string &path) {
  if (g_call.active_window && g_call.open_file_fn) g_call.open_file_fn(g_call.active_window, path);
}
void RequestNewBuffer(const std::string &content) {
  if (g_call.active_window && g_call.new_buffer_fn) g_call.new_buffer_fn(g_call.active_window, content);
}
void SetOpenTableFn(std::function<bool(RedactorWindow *, std::string, std::string)> fn) {
  g_call.open_table_fn = std::move(fn);
}
bool RequestOpenTable(const std::string &title, const std::string &csv) {
  if (g_call.active_window && g_call.open_table_fn) {
    return g_call.open_table_fn(g_call.active_window, title, csv);
  }
  return false;
}
void RequestOpenDiff(const std::string &title, const std::string &patch) {
  if (g_call.active_window && g_open_diff_fn) g_open_diff_fn(g_call.active_window, title, patch);
}
double QueryZoom(const std::string &target) {
  return (g_call.active_window && g_call.get_zoom_fn) ? g_call.get_zoom_fn(g_call.active_window, target) : 1.0;
}
bool ApplyZoom(const std::string &target, double factor) {
  return (g_call.active_window && g_call.set_zoom_fn) ? g_call.set_zoom_fn(g_call.active_window, target, factor) : false;
}
std::string GetWorkspaceRoot() {
  if (g_call.active_window) {
    if (g_call.get_workspace_root_fn) return g_call.get_workspace_root_fn(g_call.active_window);
    if (g_project_root_fn) return g_project_root_fn(g_call.active_window);
  }
  return "";
}
std::string GetWorkspaceActiveFile() {
  return GetEditorFilePath();
}
std::vector<std::string> GetWorkspaceOpenFiles() {
  return (g_call.active_window && g_call.get_open_files_fn) ? g_call.get_open_files_fn(g_call.active_window) : std::vector<std::string>{};
}
std::vector<std::string> FindWorkspaceFiles(const std::string &pattern) {
  return (g_call.active_window && g_call.find_files_fn) ? g_call.find_files_fn(g_call.active_window, pattern) : std::vector<std::string>{};
}

bool SetStatusBarItem(const std::string &id, const std::string &text, const std::string &command_id) {
  for (auto &item : g_status_bar_items) {
    if (item.id == id) {
      item.text = text;
      item.command_id = command_id;
      return true;
    }
  }
  g_status_bar_items.push_back({id, text, command_id});
  return true;
}

std::string GetStatusBarItem(const std::string &id) {
  for (const auto &item : g_status_bar_items) {
    if (item.id == id) return item.text;
  }
  return "";
}

bool RemoveStatusBarItem(const std::string &id) {
  for (auto it = g_status_bar_items.begin(); it != g_status_bar_items.end(); ++it) {
    if (it->id == id) {
      g_status_bar_items.erase(it);
      return true;
    }
  }
  return false;
}

std::vector<StatusBarItem> GetStatusBarItems() {
  return g_status_bar_items;
}

void ClearStatusBarItems() {
  g_status_bar_items.clear();
}

int GetWindowWidth() {
  return (g_call.active_window && g_call.get_window_width_fn) ? g_call.get_window_width_fn(g_call.active_window) : 0;
}

int GetWindowHeight() {
  return (g_call.active_window && g_call.get_window_height_fn) ? g_call.get_window_height_fn(g_call.active_window) : 0;
}

bool IsWindowFocused() {
  return (g_call.active_window && g_call.is_window_focused_fn) ? g_call.is_window_focused_fn(g_call.active_window) : false;
}

bool ShowActionPrompt(const std::string &title, const std::string &message, const std::vector<std::string> &actions, const std::string &on_result) {
  if (!g_call.active_window || !g_call.show_modal_fn) return false;
  DeclarativeWidget prompt = DeclarativeWidget::Modal(title.empty() ? "Action Required" : title);
  prompt.style.background_color = 0x2a2e42FF;
  prompt.style.border_color = 0x3b4261FF;
  prompt.style.padding_x = 16.0f;
  prompt.style.padding_y = 16.0f;

  if (!message.empty()) {
    prompt.children.push_back(DeclarativeWidget::Text(message));
    prompt.children.push_back(DeclarativeWidget::Gap(0, 12));
  }

  std::vector<DeclarativeWidget> row_children;
  for (const auto &act : actions) {
    row_children.push_back(DeclarativeWidget::Button(act, act));
    row_children.push_back(DeclarativeWidget::Gap(8, 0));
  }
  if (!row_children.empty()) {
    row_children.pop_back();
  }
  prompt.children.push_back(DeclarativeWidget::Row(std::move(row_children)));

  g_call.show_modal_fn(g_call.active_window, std::move(prompt), g_call.active_runner, on_result);
  return true;
}

bool ShowQuickPick(const std::vector<QuickPickItem> &items, const std::string &placeholder, const std::string &on_result) {
  if (!g_call.active_window || !g_call.show_quick_pick_fn) return false;
  g_call.show_quick_pick_fn(g_call.active_window, items, placeholder, g_call.active_runner, on_result);
  return true;
}

bool SetDiagnostics(const std::string &file_path, const std::string &collection_id, const std::vector<LspDiagnostic> &diags)
{
  if (file_path.empty()) return false;
  std::string norm = _NormalizeDiagPath(file_path);
  std::string col = collection_id.empty() ? "default" : collection_id;

  if (diags.empty()) {
    auto it = g_diagnostics_by_file.find(norm);
    if (it != g_diagnostics_by_file.end()) {
      it->second.erase(col);
      if (it->second.empty()) {
        g_diagnostics_by_file.erase(it);
      }
    }
  } else {
    std::vector<LspDiagnostic> copy = diags;
    for (auto &d : copy) {
      if (d.uri.empty()) d.uri = NormalizePath(norm);
    }
    g_diagnostics_by_file[norm][col] = std::move(copy);
  }

  if (g_diagnostics_changed_fn) {
    g_diagnostics_changed_fn(norm);
  }
  return true;
}

bool ClearDiagnostics(const std::string &file_path, const std::string &collection_id)
{
  if (file_path.empty()) return false;
  std::string norm = _NormalizeDiagPath(file_path);

  auto it = g_diagnostics_by_file.find(norm);
  if (it == g_diagnostics_by_file.end()) {
    for (auto iter = g_diagnostics_by_file.begin(); iter != g_diagnostics_by_file.end(); ++iter) {
      if (FS::SamePath(iter->first, norm) || FS::SamePath(iter->first, file_path)) {
        it = iter;
        norm = iter->first;
        break;
      }
    }
  }

  if (it != g_diagnostics_by_file.end()) {
    if (collection_id.empty()) {
      g_diagnostics_by_file.erase(it);
    } else {
      it->second.erase(collection_id);
      if (it->second.empty()) {
        g_diagnostics_by_file.erase(it);
      }
    }
  }

  if (g_diagnostics_changed_fn) {
    g_diagnostics_changed_fn(norm);
  }
  return true;
}

bool ClearAllDiagnostics()
{
  g_diagnostics_by_file.clear();
  if (g_diagnostics_changed_fn) {
    g_diagnostics_changed_fn("");
  }
  return true;
}

std::vector<LspDiagnostic> GetDiagnostics(const std::string &file_path, const std::string &collection_id)
{
  if (file_path.empty()) return {};
  std::string norm = _NormalizeDiagPath(file_path);

  auto it = g_diagnostics_by_file.find(norm);
  if (it == g_diagnostics_by_file.end()) {
    for (auto iter = g_diagnostics_by_file.begin(); iter != g_diagnostics_by_file.end(); ++iter) {
      if (FS::SamePath(iter->first, norm) || FS::SamePath(iter->first, file_path)) {
        it = iter;
        break;
      }
    }
  }

  if (it == g_diagnostics_by_file.end()) return {};

  if (!collection_id.empty()) {
    auto col_it = it->second.find(collection_id);
    if (col_it != it->second.end()) return col_it->second;
    return {};
  }

  std::vector<LspDiagnostic> result;
  for (const auto &[cid, list] : it->second) {
    result.insert(result.end(), list.begin(), list.end());
  }
  return result;
}

void SetDiagnosticsChangedFn(std::function<void(const std::string &file_path)> fn)
{
  g_diagnostics_changed_fn = std::move(fn);
}

static std::unordered_map<std::string, std::map<std::string, std::vector<Decoration>>> g_decorations_by_file;
static std::function<void(const std::string &file_path)> g_decorations_changed_fn;

static std::string _NormalizeDecoPath(std::string_view path)
{
  if (path.empty()) return "";
  std::string p(path);
  if (p.rfind("file://", 0) == 0) {
    p = UriToPath(p);
  }
  std::string root = ScriptHost::GetWorkspaceRoot();
  std::filesystem::path fp(p);
  if (fp.is_relative() && !root.empty()) {
    fp = std::filesystem::path(root) / fp;
  }
  return fp.lexically_normal().string();
}

bool SetDecorations(const std::string &file_path, const std::string &collection_id, const std::vector<Decoration> &decs)
{
  if (file_path.empty()) return false;
  std::string norm = _NormalizeDecoPath(file_path);
  std::string col = collection_id.empty() ? "default" : collection_id;

  if (decs.empty()) {
    auto it = g_decorations_by_file.find(norm);
    if (it != g_decorations_by_file.end()) {
      it->second.erase(col);
      if (it->second.empty()) {
        g_decorations_by_file.erase(it);
      }
    }
  } else {
    g_decorations_by_file[norm][col] = decs;
  }

  if (g_decorations_changed_fn) {
    g_decorations_changed_fn(norm);
  }
  return true;
}

bool AddDecoration(const std::string &file_path, const std::string &collection_id, const Decoration &dec)
{
  if (file_path.empty()) return false;
  std::string norm = _NormalizeDecoPath(file_path);
  std::string col = collection_id.empty() ? "default" : collection_id;
  g_decorations_by_file[norm][col].push_back(dec);
  if (g_decorations_changed_fn) {
    g_decorations_changed_fn(norm);
  }
  return true;
}

bool ClearDecorations(const std::string &file_path, const std::string &collection_id)
{
  if (file_path.empty()) return false;
  std::string norm = _NormalizeDecoPath(file_path);

  auto it = g_decorations_by_file.find(norm);
  if (it == g_decorations_by_file.end()) {
    for (auto iter = g_decorations_by_file.begin(); iter != g_decorations_by_file.end(); ++iter) {
      if (FS::SamePath(iter->first, norm) || FS::SamePath(iter->first, file_path)) {
        it = iter;
        norm = iter->first;
        break;
      }
    }
  }

  if (it != g_decorations_by_file.end()) {
    if (collection_id.empty()) {
      g_decorations_by_file.erase(it);
    } else {
      it->second.erase(collection_id);
      if (it->second.empty()) {
        g_decorations_by_file.erase(it);
      }
    }
  }

  if (g_decorations_changed_fn) {
    g_decorations_changed_fn(norm);
  }
  return true;
}

bool ClearAllDecorations(const std::string &collection_id)
{
  if (collection_id.empty()) {
    g_decorations_by_file.clear();
  } else {
    for (auto it = g_decorations_by_file.begin(); it != g_decorations_by_file.end(); ) {
      it->second.erase(collection_id);
      if (it->second.empty()) it = g_decorations_by_file.erase(it);
      else ++it;
    }
  }
  if (g_decorations_changed_fn) {
    g_decorations_changed_fn("");
  }
  return true;
}

std::vector<Decoration> GetDecorations(const std::string &file_path, const std::string &collection_id)
{
  if (file_path.empty()) return {};
  std::string norm = _NormalizeDecoPath(file_path);

  auto it = g_decorations_by_file.find(norm);
  if (it == g_decorations_by_file.end()) {
    for (auto iter = g_decorations_by_file.begin(); iter != g_decorations_by_file.end(); ++iter) {
      if (FS::SamePath(iter->first, norm) || FS::SamePath(iter->first, file_path)) {
        it = iter;
        break;
      }
    }
  }

  if (it == g_decorations_by_file.end()) return {};

  if (!collection_id.empty()) {
    auto col_it = it->second.find(collection_id);
    if (col_it != it->second.end()) return col_it->second;
    return {};
  }

  std::vector<Decoration> result;
  for (const auto &[cid, list] : it->second) {
    result.insert(result.end(), list.begin(), list.end());
  }
  return result;
}

void SetDecorationsChangedFn(std::function<void(const std::string &file_path)> fn)
{
  g_decorations_changed_fn = std::move(fn);
}

static ScriptHost::DocumentEvent g_last_document_event;

DocumentEvent GetLastDocumentEvent()
{
  return g_last_document_event;
}

void ClearLastDocumentEvent()
{
  g_last_document_event = {};
}

static uint64_t g_document_event_count = 0;

uint64_t DocumentEventCount()
{
  return g_document_event_count;
}

void DispatchDocumentEvent(DocumentEventKind kind, const std::string &path)
{
  thread_local bool s_in_dispatch_event = false;
  if (s_in_dispatch_event) return;
  s_in_dispatch_event = true;
  g_document_event_count++;

  g_last_document_event = {kind, path};

  const char *umka_fn1 = nullptr;
  const char *umka_fn2 = nullptr;
  switch (kind) {
    case DocumentEventKind::DID_OPEN:
      umka_fn1 = "onDidOpenTextDocument";
      umka_fn2 = "onDidOpen";
      break;
    case DocumentEventKind::DID_CHANGE:
      umka_fn1 = "onDidChangeTextDocument";
      umka_fn2 = "onDidChange";
      break;
    case DocumentEventKind::DID_SAVE:
      umka_fn1 = "onDidSaveTextDocument";
      umka_fn2 = "onDidSave";
      break;
    case DocumentEventKind::DID_CHANGE_ACTIVE:
      umka_fn1 = "onDidChangeActiveEditor";
      umka_fn2 = "onDidChangeActive";
      break;
  }

  // 1. Umka runners
  // Check active runner first
  auto active_umka = g_call.active_runner.Lock();
  if (active_umka) {
    if (active_umka->HasEntry(umka_fn1)) {
      active_umka->CallEntryWithStrArgs(umka_fn1, {path});
    } else if (active_umka->HasEntry(umka_fn2)) {
      active_umka->CallEntryWithStrArgs(umka_fn2, {path});
    }
  }

  for (const auto &[name, weak_r] : g_plugin_umka_runners) {
    if (auto r = weak_r.Lock()) {
      if (r.get() == active_umka.get()) continue;
      if (r->HasEntry(umka_fn1)) {
        WeakRef<UmkaRunner> prev = g_call.active_runner;
        SetActiveRunner(r);
        r->CallEntryWithStrArgs(umka_fn1, {path});
        SetActiveRunner(prev);
      } else if (r->HasEntry(umka_fn2)) {
        WeakRef<UmkaRunner> prev = g_call.active_runner;
        SetActiveRunner(r);
        r->CallEntryWithStrArgs(umka_fn2, {path});
        SetActiveRunner(prev);
      }
    }
  }

  // 2. Lua runners
  auto active_lua = LuaHostApi::GetActiveRunner().Lock();
  if (active_lua) {
    active_lua->CallDocumentEvent((int)kind, path);
  }

  for (const auto &[name, weak_r] : g_plugin_lua_runners) {
    if (auto r = weak_r.Lock()) {
      if (r.get() == active_lua.get()) continue;
      WeakRef<LuaRunner> prev = LuaHostApi::GetActiveRunner();
      LuaHostApi::SetActiveRunner(r);
      r->CallDocumentEvent((int)kind, path);
      LuaHostApi::SetActiveRunner(prev);
    }
  }

  s_in_dispatch_event = false;
}

void DispatchKeyEvent(const std::string &key)
{
  auto active_lua = LuaHostApi::GetActiveRunner().Lock();
  if (active_lua) {
    active_lua->CallKeyEvent(key);
  }

  for (const auto &[name, weak_r] : g_plugin_lua_runners) {
    if (auto r = weak_r.Lock()) {
      if (r.get() == active_lua.get()) continue;
      WeakRef<LuaRunner> prev = LuaHostApi::GetActiveRunner();
      LuaHostApi::SetActiveRunner(r);
      r->CallKeyEvent(key);
      LuaHostApi::SetActiveRunner(prev);
    }
  }
}

int PushWidget(DeclarativeWidget widget) {
  return ::PushWidget(std::move(widget));
}
bool ValidHandle(int handle) {
  return ::ValidHandle(handle);
}
DeclarativeWidget *GetWidget(int handle) {
  return ::ValidHandle(handle) ? &g_call.widget_arena[handle] : nullptr;
}

bool SetPanelRoot(int handle) {
  return SetRootOfCurrentPanel(handle);
}

bool SetPanelRootWidget(DeclarativeWidget widget) {
  if (g_call.current_panel.empty()) return false;
  WireClicks(widget, g_call.current_panel);
  g_call.panel_root = std::move(widget);
  g_call.have_panel_root = true;
  return true;
}

void SetActiveLuaPlugin(const std::string &plugin) {
  g_call.active_lua_plugin = plugin;
}

void SetCurrentPanel(const std::string &key) {
  g_call.current_panel = key;
  g_call.have_panel_root = false;
}
bool TakePanelRoot(DeclarativeWidget &out) {
  if (!g_call.have_panel_root) return false;
  out = std::move(g_call.panel_root);
  g_call.have_panel_root = false;
  return true;
}
std::vector<PanelEvent> TakePanelEvents() {
  std::vector<PanelEvent> events;
  events.swap(g_panel_events);
  return events;
}

void QueuePanelEvent(const std::string &panel, const std::string &id) {
  g_panel_events.push_back({panel, id});
}

static std::function<std::string(RedactorWindow *, const std::string &)> g_get_modal_text;
static std::function<bool(RedactorWindow *, const std::string &, const std::string &)> g_set_modal_text;

void SetPanelTextAccessors(
  std::function<std::string(const std::string &panel, const std::string &id)> get_text,
  std::function<bool(const std::string &panel, const std::string &id, const std::string &text)> set_text
) {
  g_call.get_panel_text = std::move(get_text);
  g_call.set_panel_text = std::move(set_text);
}

void SetOpenDiffFn(std::function<void(RedactorWindow *, std::string, std::string)> fn) {
  g_open_diff_fn = std::move(fn);
}

void SetModalTextAccessors(
  std::function<std::string(RedactorWindow *, const std::string &)> get_text,
  std::function<bool(RedactorWindow *, const std::string &, const std::string &)> set_text
) {
  g_get_modal_text = std::move(get_text);
  g_set_modal_text = std::move(set_text);
}

std::string GetDeclarativeInputText(const std::string &id) {
  if (!g_call.current_panel.empty() && g_call.get_panel_text) {
    return g_call.get_panel_text(g_call.current_panel, id);
  }
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  const std::string &plugin = runner ? runner->plugin_name : g_call.active_lua_plugin;
  if (!plugin.empty() && g_call.get_panel_text) {
    std::string text = g_call.get_panel_text(plugin, id);
    if (!text.empty()) return text;
  }
  if (g_call.active_window && g_get_modal_text) {
    return g_get_modal_text(g_call.active_window, id);
  }
  return "";
}

bool SetDeclarativeInputText(const std::string &id, const std::string &text) {
  if (!g_call.current_panel.empty() && g_call.set_panel_text) {
    return g_call.set_panel_text(g_call.current_panel, id, text);
  }
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  const std::string &plugin = runner ? runner->plugin_name : g_call.active_lua_plugin;
  if (!plugin.empty() && g_call.set_panel_text) {
    if (g_call.set_panel_text(plugin, id, text)) return true;
  }
  if (g_call.active_window && g_set_modal_text) {
    return g_set_modal_text(g_call.active_window, id, text);
  }
  return false;
}

} // namespace ScriptHost

ScriptHost::CallState ScriptHost::SwapCallState(CallState next)
{
  CallState previous = std::move(g_call);
  g_call = std::move(next);
  return previous;
}
