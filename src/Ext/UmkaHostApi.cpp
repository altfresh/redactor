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

// Set by UmkaHostApi::SetActiveBuffer, read by the editor.* trampolines
// below. Null (buffer == nullptr) when no editor was active — every
// editor.* function degrades to an empty/zero result in that case rather
// than crashing, since a plugin command can run with no editor focused.
Buffer *g_active_buffer = nullptr;
BufferCurs g_active_cursor_a = {};
BufferCurs g_active_cursor_b = {};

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
  umkaGetResult(params, result)->intVal = g_active_buffer ? g_active_cursor_a.line : 0;
}

void Umka_GetCursorCol(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = g_active_buffer ? g_active_cursor_a.column : 0;
}

void Umka_HasSelection(UmkaStackSlot *params, UmkaStackSlot *result)
{
  bool has = g_active_buffer && !Buffer::CursorsEqual(g_active_cursor_a, g_active_cursor_b);
  umkaGetResult(params, result)->intVal = has ? 1 : 0;
}

void Umka_GetSelectionText(UmkaStackSlot *params, UmkaStackSlot *result)
{
  Umka *umka = umkaGetInstance(result);
  std::string text;
  if (g_active_buffer && !Buffer::CursorsEqual(g_active_cursor_a, g_active_cursor_b)) {
    BufferCurs from = std::min(g_active_cursor_a, g_active_cursor_b);
    BufferCurs to = std::max(g_active_cursor_a, g_active_cursor_b);
    text = g_active_buffer->GetRange({from, to});
  }
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umka, text.c_str());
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
    "fn getSelectionText*(): str\n");

  ok = runner.AddFunc("getText", &Umka_GetText) && ok;
  ok = runner.AddFunc("getLineCount", &Umka_GetLineCount) && ok;
  ok = runner.AddFunc("getLine", &Umka_GetLine) && ok;
  ok = runner.AddFunc("getCursorLine", &Umka_GetCursorLine) && ok;
  ok = runner.AddFunc("getCursorCol", &Umka_GetCursorCol) && ok;
  ok = runner.AddFunc("hasSelection", &Umka_HasSelection) && ok;
  ok = runner.AddFunc("getSelectionText", &Umka_GetSelectionText) && ok;
  return ok;
}

void SetActiveBuffer(Buffer *buffer, BufferCurs cursor_a, BufferCurs cursor_b)
{
  g_active_buffer = buffer;
  g_active_cursor_a = cursor_a;
  g_active_cursor_b = cursor_b;
}

} // namespace UmkaHostApi
