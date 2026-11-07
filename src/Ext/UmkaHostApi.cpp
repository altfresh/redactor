#include "UmkaHostApi.hpp"
#include "ScriptHostInternal.hpp"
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
using namespace ScriptHost::Internal;
using ScriptHost::PushWidget;
using ScriptHost::ValidHandle;
using ScriptHost::SetRootOfCurrentPanel;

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

void Umka_SetRoot(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = SetRootOfCurrentPanel((int)umkaGetParam(params, 0)->intVal) ? 1 : 0;
}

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

bool RegisterPanelModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("panel.um", "fn setRoot*(root: int): bool\n");
  ok = runner.AddFunc("setRoot", &Umka_SetRoot) && ok;
  return ok;
}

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

static bool SqliteCallerPermitted()
{
  RefCnt<UmkaRunner> runner = g_call.active_runner.Lock();
  return runner && SqliteHostApi::Permitted(*runner);
}

static const char *const kSqlitePermissionDenied = "Permission denied: 'sqlite' or 'database' required";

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
