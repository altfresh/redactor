#include "QuickJsHostApi.hpp"
#include "QuickJsRunner.hpp"
#include "Doctor/Doctor.hpp"
#include "Notify.hpp"
#include "UmkaHostApi.hpp"
#include "TextEngine/Buffer.hpp"
#include "quickjs.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstddef>
#include <string>

// Same functions and semantics as the Lua modules in LuaHostApi.cpp: lines and
// columns are 0-based, and reads with no focused editor give ""/0/false.

// Argument i as text. A missing or null argument is an error unless a fallback is given.
static bool ArgText(JSContext *ctx, int argc, JSValueConst *argv, int i, std::string &out, const char *fallback = nullptr)
{
  if (i >= argc || JS_IsUndefined(argv[i]) || JS_IsNull(argv[i])) {
    if (!fallback) {
      JS_ThrowTypeError(ctx, "argument %d must be a string", i + 1);
      return false;
    }
    out = fallback;
    return true;
  }
  size_t len = 0;
  const char *s = JS_ToCStringLen(ctx, &len, argv[i]);
  if (!s) return false;
  out.assign(s, len);
  JS_FreeCString(ctx, s);
  return true;
}

// Argument i as an integer, like luaL_checkinteger: a number with no fraction.
static bool ArgInt(JSContext *ctx, int argc, JSValueConst *argv, int i, int &out)
{
  if (i >= argc || !JS_IsNumber(argv[i])) {
    JS_ThrowTypeError(ctx, "argument %d must be an integer", i + 1);
    return false;
  }
  double d = 0;
  if (JS_ToFloat64(ctx, &d, argv[i]) != 0) return false;
  if (d != std::trunc(d) || std::fabs(d) > (double)INT_MAX) {
    JS_ThrowTypeError(ctx, "argument %d must be an integer", i + 1);
    return false;
  }
  out = (int)d;
  return true;
}

static JSValue NewText(JSContext *ctx, const std::string &text)
{
  return JS_NewStringLen(ctx, text.data(), text.size());
}

// ==================== commands module ====================

static JSValue JsLogMessage(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string msg;
  if (!ArgText(ctx, argc, argv, 0, msg, "")) return JS_EXCEPTION;
  Doctor::LogInfo("[JsPlugin] %s", msg.c_str());
  return JS_UNDEFINED;
}

static JSValue JsNotifyInfo(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string title, msg;
  if (!ArgText(ctx, argc, argv, 0, title, "") || !ArgText(ctx, argc, argv, 1, msg, "")) return JS_EXCEPTION;
  Doctor::LogInfo("[JsPlugin] %s: %s", title.c_str(), msg.c_str());
  ExtNotify::Send(ExtNotify::Level::INFO, title, msg);
  return JS_UNDEFINED;
}

static JSValue JsNotifyWarning(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string title, msg;
  if (!ArgText(ctx, argc, argv, 0, title, "") || !ArgText(ctx, argc, argv, 1, msg, "")) return JS_EXCEPTION;
  Doctor::LogWarning("[JsPlugin] %s: %s", title.c_str(), msg.c_str());
  ExtNotify::Send(ExtNotify::Level::WARN, title, msg);
  return JS_UNDEFINED;
}

static JSValue JsNotifyError(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string title, msg;
  if (!ArgText(ctx, argc, argv, 0, title, "") || !ArgText(ctx, argc, argv, 1, msg, "")) return JS_EXCEPTION;
  Doctor::LogError("[JsPlugin] %s: %s", title.c_str(), msg.c_str());
  ExtNotify::Send(ExtNotify::Level::FAILED, title, msg);
  return JS_UNDEFINED;
}

// ==================== editor module ====================

static JSValue JsGetText(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  std::string text = buf ? buf->GetRange(buf->GetWholeRange()) : "";
  return NewText(ctx, text);
}

static JSValue JsGetLineCount(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  return JS_NewInt32(ctx, buf ? (int32_t)buf->lines.size() : 0);
}

static JSValue JsGetLine(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  int line = 0;
  if (!ArgInt(ctx, argc, argv, 0, line)) return JS_EXCEPTION;
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  if (buf && line >= 0 && line < (int)buf->lines.size()) return NewText(ctx, buf->lines[line].data);
  return NewText(ctx, "");
}

static JSValue JsGetCursorLine(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  return JS_NewInt32(ctx, buf ? UmkaHostApi::GetCursorA().line : 0);
}

static JSValue JsGetCursorCol(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  return JS_NewInt32(ctx, buf ? UmkaHostApi::GetCursorA().column : 0);
}

static JSValue JsHasSelection(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  bool has = buf && !Buffer::CursorsEqual(UmkaHostApi::GetCursorA(), UmkaHostApi::GetCursorB());
  return JS_NewBool(ctx, has);
}

static JSValue JsGetSelectionText(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  BufferCurs a = UmkaHostApi::GetCursorA(), b = UmkaHostApi::GetCursorB();
  std::string text;
  if (buf && !Buffer::CursorsEqual(a, b)) {
    text = buf->GetRange({std::min(a, b), std::max(a, b)});
  }
  return NewText(ctx, text);
}

static JSValue JsInsertText(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  int line = 0, col = 0;
  std::string text;
  if (!ArgInt(ctx, argc, argv, 0, line) || !ArgInt(ctx, argc, argv, 1, col) || !ArgText(ctx, argc, argv, 2, text)) {
    return JS_EXCEPTION;
  }
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  if (buf) {
    BufferCurs pos{line, col};
    UmkaHostApi::ApplyEdits({{pos, pos, text}});
  }
  return JS_NewBool(ctx, buf != nullptr);
}

static JSValue JsRemove(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  int from_line = 0, from_col = 0, to_line = 0, to_col = 0;
  if (!ArgInt(ctx, argc, argv, 0, from_line) || !ArgInt(ctx, argc, argv, 1, from_col) ||
      !ArgInt(ctx, argc, argv, 2, to_line) || !ArgInt(ctx, argc, argv, 3, to_col)) {
    return JS_EXCEPTION;
  }
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  if (buf) {
    UmkaHostApi::ApplyEdits({{{from_line, from_col}, {to_line, to_col}, ""}});
  }
  return JS_NewBool(ctx, buf != nullptr);
}

static JSValue JsReplaceSelection(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string text;
  if (!ArgText(ctx, argc, argv, 0, text)) return JS_EXCEPTION;
  Buffer *buf = UmkaHostApi::GetActiveBuffer();
  BufferCurs a = UmkaHostApi::GetCursorA(), b = UmkaHostApi::GetCursorB();
  bool has = buf && !Buffer::CursorsEqual(a, b);
  if (has) {
    UmkaHostApi::ApplyEdits({{std::min(a, b), std::max(a, b), text}});
  }
  return JS_NewBool(ctx, has);
}

static JSValue JsOpenFile(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string path;
  if (!ArgText(ctx, argc, argv, 0, path)) return JS_EXCEPTION;
  UmkaHostApi::RequestOpenFile(path);
  return JS_UNDEFINED;
}

static JSValue JsNewBuffer(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string content;
  if (!ArgText(ctx, argc, argv, 0, content)) return JS_EXCEPTION;
  UmkaHostApi::RequestNewBuffer(content);
  return JS_UNDEFINED;
}

static JSValue JsOpenDiff(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string title, patch;
  if (!ArgText(ctx, argc, argv, 0, title) || !ArgText(ctx, argc, argv, 1, patch)) return JS_EXCEPTION;
  UmkaHostApi::RequestOpenDiff(title, patch);
  return JS_UNDEFINED;
}

static JSValue JsOpenTable(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string title, csv;
  if (!ArgText(ctx, argc, argv, 0, title) || !ArgText(ctx, argc, argv, 1, csv)) return JS_EXCEPTION;
  return JS_NewBool(ctx, UmkaHostApi::RequestOpenTable(title, csv));
}

static JSValue JsGetFilePath(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  return NewText(ctx, UmkaHostApi::GetEditorFilePath());
}

static JSValue JsGetLanguage(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  return NewText(ctx, UmkaHostApi::GetEditorLanguage());
}

static JSValue JsIsDirty(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  return JS_NewBool(ctx, UmkaHostApi::GetEditorIsDirty());
}

static JSValue JsSave(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  return JS_NewBool(ctx, UmkaHostApi::SaveActiveEditor());
}

static JSValue JsSetCursor(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  int line = 0, col = 0;
  if (!ArgInt(ctx, argc, argv, 0, line) || !ArgInt(ctx, argc, argv, 1, col)) return JS_EXCEPTION;
  return JS_NewBool(ctx, UmkaHostApi::SetEditorSelection(BufferCurs{line, col}, BufferCurs{line, col}));
}

static JSValue JsSetSelection(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  int from_line = 0, from_col = 0, to_line = 0, to_col = 0;
  if (!ArgInt(ctx, argc, argv, 0, from_line) || !ArgInt(ctx, argc, argv, 1, from_col) ||
      !ArgInt(ctx, argc, argv, 2, to_line) || !ArgInt(ctx, argc, argv, 3, to_col)) {
    return JS_EXCEPTION;
  }
  return JS_NewBool(ctx, UmkaHostApi::SetEditorSelection(BufferCurs{from_line, from_col}, BufferCurs{to_line, to_col}));
}

// ==================== installing the modules ====================

namespace {

struct FnEntry {
  const char *name;
  JSCFunction *fn;
  int arity;
};

const FnEntry kCommandsFns[] = {
  {"logMessage", JsLogMessage, 1},
  {"notifyInfo", JsNotifyInfo, 2},
  {"notifyWarning", JsNotifyWarning, 2},
  {"notifyError", JsNotifyError, 2},
};

const FnEntry kEditorFns[] = {
  {"getText", JsGetText, 0},
  {"getLineCount", JsGetLineCount, 0},
  {"getLine", JsGetLine, 1},
  {"getCursorLine", JsGetCursorLine, 0},
  {"getCursorCol", JsGetCursorCol, 0},
  {"hasSelection", JsHasSelection, 0},
  {"getSelectionText", JsGetSelectionText, 0},
  {"insertText", JsInsertText, 3},
  {"remove", JsRemove, 4},
  {"replaceSelection", JsReplaceSelection, 1},
  {"openFile", JsOpenFile, 1},
  {"newBuffer", JsNewBuffer, 1},
  {"openTable", JsOpenTable, 2},
  {"open_table", JsOpenTable, 2},
  {"openDiff", JsOpenDiff, 2},
  {"getFilePath", JsGetFilePath, 0},
  {"getLanguage", JsGetLanguage, 0},
  {"isDirty", JsIsDirty, 0},
  {"save", JsSave, 0},
  {"setCursor", JsSetCursor, 2},
  {"setSelection", JsSetSelection, 4},
};

template <size_t N>
bool SetFunctions(JSContext *ctx, JSValueConst obj, const FnEntry (&entries)[N])
{
  for (const FnEntry &entry : entries) {
    JSValue fn = JS_NewCFunction(ctx, entry.fn, entry.name, entry.arity);
    if (JS_SetPropertyStr(ctx, obj, entry.name, fn) < 0) return false;
  }
  return true;
}

} // namespace

bool QuickJsHostApi::InstallModules(JSContext *ctx)
{
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue redactor = JS_NewObject(ctx);
  JSValue commands = JS_NewObject(ctx);
  JSValue editor = JS_NewObject(ctx);
  bool ok = SetFunctions(ctx, commands, kCommandsFns) && SetFunctions(ctx, editor, kEditorFns);
  JS_SetPropertyStr(ctx, redactor, "commands", commands);
  JS_SetPropertyStr(ctx, redactor, "editor", editor);
  JS_SetPropertyStr(ctx, global, "redactor", redactor);
  JS_FreeValue(ctx, global);
  return ok;
}

bool QuickJsRunner::RegisterHostModules()
{
  if (!ctx) {
    last_error = "QuickJS context not initialized";
    return false;
  }
  return QuickJsHostApi::InstallModules(ctx);
}
