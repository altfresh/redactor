#include "UmkaHostApi.hpp"
#include "Doctor/Doctor.hpp"
#include <algorithm>

namespace {

const char *ParamStr(UmkaStackSlot *params, int index)
{
  const char *s = (const char *)umkaGetParam(params, index)->ptrVal;
  return s ? s : "";
}

void Umka_Log(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Doctor::LogInfo("[UmkaPlugin] %s", ParamStr(params, 0));
}

void Umka_NotifyInfo(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Doctor::LogInfo("[UmkaPlugin] %s: %s", ParamStr(params, 0), ParamStr(params, 1));
}

void Umka_NotifyWarning(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Doctor::LogWarning("[UmkaPlugin] %s: %s", ParamStr(params, 0), ParamStr(params, 1));
}

void Umka_NotifyError(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Doctor::LogError("[UmkaPlugin] %s: %s", ParamStr(params, 0), ParamStr(params, 1));
}

// Set by UmkaHostApi::SetActiveEditor, read/called by the editor.*
// trampolines below. g_active_buffer == nullptr means no editor was
// active — every editor.* function degrades to an empty/zero/no-op
// result in that case rather than crashing, since a plugin command can
// run with no editor focused (or outside a window context, as in tests).
Buffer *g_active_buffer = nullptr;
std::function<BufferCurs()> g_get_cursor_a;
std::function<BufferCurs()> g_get_cursor_b;
std::function<void(std::vector<UmkaHostApi::BufferEdit>)> g_apply_edits;

// Read fresh each time rather than once per command, so a script that
// mutates the buffer and then reads the cursor sees the post-edit
// position (apply_edits moves the real cursor as a side effect).
BufferCurs CursorA() { return g_get_cursor_a ? g_get_cursor_a() : BufferCurs{}; }
BufferCurs CursorB() { return g_get_cursor_b ? g_get_cursor_b() : BufferCurs{}; }

void Umka_GetText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::string text = g_active_buffer ? g_active_buffer->GetRange(g_active_buffer->GetWholeRange()) : "";
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, text.c_str());
}

void Umka_GetLineCount(UmkaStackSlot *params, UmkaStackSlot *result)
{
  int count = g_active_buffer ? (int)g_active_buffer->lines.size() : 0;
  umkaGetResult(params, result)->intVal = count;
}

void Umka_GetLine(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  int line = (int)umkaGetParam(params, 0)->intVal;
  std::string text;
  if (g_active_buffer && line >= 0 && line < (int)g_active_buffer->lines.size())
    text = g_active_buffer->lines[line].data;
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, text.c_str());
}

void Umka_GetCursorLine(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = g_active_buffer ? CursorA().line : 0;
}

void Umka_GetCursorCol(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = g_active_buffer ? CursorA().column : 0;
}

void Umka_HasSelection(UmkaStackSlot *params, UmkaStackSlot *result)
{
  bool has = g_active_buffer && !Buffer::CursorsEqual(CursorA(), CursorB());
  umkaGetResult(params, result)->intVal = has ? 1 : 0;
}

void Umka_GetSelectionText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::string text;
  BufferCurs a = CursorA(), b = CursorB();
  if (g_active_buffer && !Buffer::CursorsEqual(a, b)) {
    text = g_active_buffer->GetRange({std::min(a, b), std::max(a, b)});
  }
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, text.c_str());
}

void Umka_InsertText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  bool ok = g_active_buffer && g_apply_edits;
  if (ok) {
    BufferCurs at{(int)umkaGetParam(params, 0)->intVal, (int)umkaGetParam(params, 1)->intVal};
    g_apply_edits({UmkaHostApi::BufferEdit{at, at, ParamStr(params, 2)}});
  }
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_Remove(UmkaStackSlot *params, UmkaStackSlot *result)
{
  bool ok = g_active_buffer && g_apply_edits;
  if (ok) {
    BufferCurs from{(int)umkaGetParam(params, 0)->intVal, (int)umkaGetParam(params, 1)->intVal};
    BufferCurs to{(int)umkaGetParam(params, 2)->intVal, (int)umkaGetParam(params, 3)->intVal};
    g_apply_edits({UmkaHostApi::BufferEdit{from, to, ""}});
  }
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

void Umka_ReplaceSelection(UmkaStackSlot *params, UmkaStackSlot *result)
{
  BufferCurs a = CursorA(), b = CursorB();
  bool ok = g_active_buffer && g_apply_edits && !Buffer::CursorsEqual(a, b);
  if (ok) {
    g_apply_edits({UmkaHostApi::BufferEdit{std::min(a, b), std::max(a, b), ParamStr(params, 0)}});
  }
  umkaGetResult(params, result)->intVal = ok ? 1 : 0;
}

} // namespace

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
    "fn replaceSelection*(text: str): bool\n");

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
  return ok;
}

void SetActiveEditor(Buffer *buffer,
    std::function<BufferCurs()> get_cursor_a,
    std::function<BufferCurs()> get_cursor_b,
    std::function<void(std::vector<BufferEdit>)> apply_edits)
{
  g_active_buffer = buffer;
  g_get_cursor_a = std::move(get_cursor_a);
  g_get_cursor_b = std::move(get_cursor_b);
  g_apply_edits = std::move(apply_edits);
}

} // namespace UmkaHostApi
