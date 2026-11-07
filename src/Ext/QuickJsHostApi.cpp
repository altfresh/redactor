#include "QuickJsHostApi.hpp"
#include "QuickJsRunner.hpp"
#include "Doctor/Doctor.hpp"
#include "Notify.hpp"
#include "ScriptHost.hpp"
#include "GitHost.hpp"
#include "GithubHost.hpp"
#include "TextEngine/Buffer.hpp"
#include "quickjs.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

// Same functions and semantics as the Lua modules in LuaHostApi.cpp: lines and
// columns are 0-based, and reads with no focused editor give ""/0/false.

// Argument i as text. A missing or null argument is an error unless a fallback is given.
static bool ArgText(JSContext *ctx, int argc, JSValueConst *argv, int i, std::string &out, const char *fallback = nullptr)
{
  if (i >= argc || JS_IsUndefined(argv[i]) || JS_IsNull(argv[i])) {
    if (!fallback) {
      JS_ThrowTypeError(ctx, "%s", ScriptHost::ArgError(i + 1, ScriptHost::ArgType::TEXT, i >= argc ? "no value" : JS_IsNull(argv[i]) ? "null" : "undefined").c_str());
      return false;
    }
    out = fallback;
    return true;
  }
  if (!JS_IsString(argv[i])) {
    JS_ThrowTypeError(ctx, "%s", ScriptHost::ArgError(i + 1, ScriptHost::ArgType::TEXT, "non-string").c_str());
    return false;
  }
  JsCString s(ctx, argv[i]);
  if (!s) return false;
  out.assign(s.view());
  return true;
}

// Argument i as an integer, like luaL_checkinteger: a number with no fraction.
static bool ArgInt(JSContext *ctx, int argc, JSValueConst *argv, int i, int &out)
{
  if (i >= argc || !JS_IsNumber(argv[i])) {
    JS_ThrowTypeError(ctx, "%s", ScriptHost::ArgError(i + 1, ScriptHost::ArgType::INTEGER, i >= argc ? "no value" : "non-number").c_str());
    return false;
  }
  double d = 0;
  if (JS_ToFloat64(ctx, &d, argv[i]) != 0) return false;
  if (d != std::trunc(d) || std::fabs(d) > (double)INT_MAX) {
    JS_ThrowTypeError(ctx, "%s", ScriptHost::ArgError(i + 1, ScriptHost::ArgType::INTEGER, "a non-integer number").c_str());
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
  if (!ArgText(ctx, argc, argv, 0, msg, "")) return JsException();
  Doctor::LogInfo("[JsPlugin] %s", msg.c_str());
  return JsUndefined();
}

static JSValue JsNotifyInfo(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string title, msg;
  if (!ArgText(ctx, argc, argv, 0, title, "") || !ArgText(ctx, argc, argv, 1, msg, "")) return JsException();
  Doctor::LogInfo("[JsPlugin] %s: %s", title.c_str(), msg.c_str());
  ExtNotify::Send(ExtNotify::Level::INFO, title, msg);
  return JsUndefined();
}

static JSValue JsNotifyWarning(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string title, msg;
  if (!ArgText(ctx, argc, argv, 0, title, "") || !ArgText(ctx, argc, argv, 1, msg, "")) return JsException();
  Doctor::LogWarning("[JsPlugin] %s: %s", title.c_str(), msg.c_str());
  ExtNotify::Send(ExtNotify::Level::WARN, title, msg);
  return JsUndefined();
}

static JSValue JsNotifyError(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string title, msg;
  if (!ArgText(ctx, argc, argv, 0, title, "") || !ArgText(ctx, argc, argv, 1, msg, "")) return JsException();
  Doctor::LogError("[JsPlugin] %s: %s", title.c_str(), msg.c_str());
  ExtNotify::Send(ExtNotify::Level::FAILED, title, msg);
  return JsUndefined();
}

// ==================== editor module ====================

static JSValue JsGetText(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  Buffer *buf = ScriptHost::GetActiveBuffer();
  std::string text = buf ? buf->GetRange(buf->GetWholeRange()) : "";
  return NewText(ctx, text);
}

static JSValue JsGetLineCount(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  Buffer *buf = ScriptHost::GetActiveBuffer();
  return JS_NewInt32(ctx, buf ? (int32_t)buf->lines.size() : 0);
}

static JSValue JsGetLine(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  int line = 0;
  if (!ArgInt(ctx, argc, argv, 0, line)) return JsException();
  Buffer *buf = ScriptHost::GetActiveBuffer();
  if (buf && line >= 0 && line < (int)buf->lines.size()) return NewText(ctx, buf->lines[line].data);
  return NewText(ctx, "");
}

static JSValue JsGetCursorLine(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  Buffer *buf = ScriptHost::GetActiveBuffer();
  return JS_NewInt32(ctx, buf ? ScriptHost::GetCursorA().line : 0);
}

static JSValue JsGetCursorCol(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  Buffer *buf = ScriptHost::GetActiveBuffer();
  return JS_NewInt32(ctx, buf ? ScriptHost::GetCursorA().column : 0);
}

static JSValue JsHasSelection(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  Buffer *buf = ScriptHost::GetActiveBuffer();
  bool has = buf && !Buffer::CursorsEqual(ScriptHost::GetCursorA(), ScriptHost::GetCursorB());
  return JS_NewBool(ctx, has);
}

static JSValue JsGetSelectionText(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  Buffer *buf = ScriptHost::GetActiveBuffer();
  BufferCurs a = ScriptHost::GetCursorA(), b = ScriptHost::GetCursorB();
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
    return JsException();
  }
  Buffer *buf = ScriptHost::GetActiveBuffer();
  if (buf) {
    BufferCurs pos{line, col};
    ScriptHost::ApplyEdits({{pos, pos, text}});
  }
  return JS_NewBool(ctx, buf != nullptr);
}

static JSValue JsRemove(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  int from_line = 0, from_col = 0, to_line = 0, to_col = 0;
  if (!ArgInt(ctx, argc, argv, 0, from_line) || !ArgInt(ctx, argc, argv, 1, from_col) ||
      !ArgInt(ctx, argc, argv, 2, to_line) || !ArgInt(ctx, argc, argv, 3, to_col)) {
    return JsException();
  }
  Buffer *buf = ScriptHost::GetActiveBuffer();
  if (buf) {
    ScriptHost::ApplyEdits({{{from_line, from_col}, {to_line, to_col}, ""}});
  }
  return JS_NewBool(ctx, buf != nullptr);
}

static JSValue JsReplaceSelection(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string text;
  if (!ArgText(ctx, argc, argv, 0, text)) return JsException();
  Buffer *buf = ScriptHost::GetActiveBuffer();
  BufferCurs a = ScriptHost::GetCursorA(), b = ScriptHost::GetCursorB();
  bool has = buf && !Buffer::CursorsEqual(a, b);
  if (has) {
    ScriptHost::ApplyEdits({{std::min(a, b), std::max(a, b), text}});
  }
  return JS_NewBool(ctx, has);
}

static JSValue JsOpenFile(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string path;
  if (!ArgText(ctx, argc, argv, 0, path)) return JsException();
  ScriptHost::RequestOpenFile(path);
  return JsUndefined();
}

static JSValue JsNewBuffer(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string content;
  if (!ArgText(ctx, argc, argv, 0, content)) return JsException();
  ScriptHost::RequestNewBuffer(content);
  return JsUndefined();
}

static JSValue JsOpenDiff(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string title, patch;
  if (!ArgText(ctx, argc, argv, 0, title) || !ArgText(ctx, argc, argv, 1, patch)) return JsException();
  ScriptHost::RequestOpenDiff(title, patch);
  return JsUndefined();
}

static JSValue JsOpenTable(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string title, csv;
  if (!ArgText(ctx, argc, argv, 0, title) || !ArgText(ctx, argc, argv, 1, csv)) return JsException();
  return JS_NewBool(ctx, ScriptHost::RequestOpenTable(title, csv));
}

static JSValue JsGetFilePath(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  return NewText(ctx, ScriptHost::GetEditorFilePath());
}

static JSValue JsGetLanguage(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  return NewText(ctx, ScriptHost::GetEditorLanguage());
}

static JSValue JsIsDirty(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  return JS_NewBool(ctx, ScriptHost::GetEditorIsDirty());
}

static JSValue JsSave(JSContext *ctx, JSValueConst, int, JSValueConst *)
{
  return JS_NewBool(ctx, ScriptHost::SaveActiveEditor());
}

static JSValue JsSetCursor(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  int line = 0, col = 0;
  if (!ArgInt(ctx, argc, argv, 0, line) || !ArgInt(ctx, argc, argv, 1, col)) return JsException();
  return JS_NewBool(ctx, ScriptHost::SetEditorSelection(BufferCurs{line, col}, BufferCurs{line, col}));
}

static JSValue JsSetSelection(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  int from_line = 0, from_col = 0, to_line = 0, to_col = 0;
  if (!ArgInt(ctx, argc, argv, 0, from_line) || !ArgInt(ctx, argc, argv, 1, from_col) ||
      !ArgInt(ctx, argc, argv, 2, to_line) || !ArgInt(ctx, argc, argv, 3, to_col)) {
    return JsException();
  }
  return JS_NewBool(ctx, ScriptHost::SetEditorSelection(BufferCurs{from_line, from_col}, BufferCurs{to_line, to_col}));
}

// ==================== git and github modules ====================
// Only the payload parsers so far (the shared ParseGit*Text / ParseGithub*Text):
// a JavaScript plugin can't ask git or GitHub for anything yet, but the objects
// match Lua's field for field, including Lua's two spellings of some fields.

static void SetText(JSContext *ctx, JSValueConst obj, const char *name, const std::string &text)
{
  JS_SetPropertyStr(ctx, obj, name, NewText(ctx, text));
}

static JSValue NewTextArray(JSContext *ctx, const std::vector<std::string> &items)
{
  JSValue array = JS_NewArray(ctx);
  for (size_t i = 0; i < items.size(); i++) JS_SetPropertyUint32(ctx, array, (uint32_t)i, NewText(ctx, items[i]));
  return array;
}

static JSValue JsGitParseStatus(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string payload;
  if (!ArgText(ctx, argc, argv, 0, payload)) return JsException();
  GitStatusPayload parsed = ParseGitStatusText(payload);
  JSValue out = JS_NewObject(ctx);
  if (parsed.has_branch) {
    SetText(ctx, out, "branch", parsed.branch);
    JS_SetPropertyStr(ctx, out, "ahead", JS_NewInt32(ctx, parsed.ahead));
    JS_SetPropertyStr(ctx, out, "behind", JS_NewInt32(ctx, parsed.behind));
    SetText(ctx, out, "upstream", parsed.upstream);
  }
  JSValue files = JS_NewArray(ctx);
  for (size_t i = 0; i < parsed.files.size(); i++) {
    JSValue file = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, file, "staged", JS_NewBool(ctx, parsed.files[i].staged));
    SetText(ctx, file, "state", parsed.files[i].state);
    SetText(ctx, file, "path", parsed.files[i].path);
    JS_SetPropertyUint32(ctx, files, (uint32_t)i, file);
  }
  JS_SetPropertyStr(ctx, out, "files", files);
  return out;
}

static JSValue JsGitParseBranches(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string payload;
  if (!ArgText(ctx, argc, argv, 0, payload)) return JsException();
  GitBranchesPayload parsed = ParseGitBranchesText(payload);
  JSValue out = JS_NewObject(ctx);
  if (parsed.has_current) SetText(ctx, out, "current", parsed.current);
  JS_SetPropertyStr(ctx, out, "branches", NewTextArray(ctx, parsed.branches));
  return out;
}

static JSValue JsGitParseCommits(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string payload;
  if (!ArgText(ctx, argc, argv, 0, payload)) return JsException();
  std::vector<GitCommitRow> commits = ParseGitCommitsText(payload);
  JSValue out = JS_NewArray(ctx);
  for (size_t i = 0; i < commits.size(); i++) {
    JSValue commit = JS_NewObject(ctx);
    SetText(ctx, commit, "hash", commits[i].hash);
    SetText(ctx, commit, "short_hash", commits[i].short_hash);
    SetText(ctx, commit, "shortHash", commits[i].short_hash);
    SetText(ctx, commit, "author", commits[i].author);
    SetText(ctx, commit, "date", commits[i].date);
    SetText(ctx, commit, "summary", commits[i].summary);
    JS_SetPropertyUint32(ctx, out, (uint32_t)i, commit);
  }
  return out;
}

static JSValue JsGitParseStashes(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string payload;
  if (!ArgText(ctx, argc, argv, 0, payload)) return JsException();
  std::vector<GitStashRow> stashes = ParseGitStashesText(payload);
  JSValue out = JS_NewArray(ctx);
  for (size_t i = 0; i < stashes.size(); i++) {
    JSValue stash = JS_NewObject(ctx);
    SetText(ctx, stash, "index", stashes[i].index);
    SetText(ctx, stash, "date", stashes[i].date);
    SetText(ctx, stash, "message", stashes[i].message);
    JS_SetPropertyUint32(ctx, out, (uint32_t)i, stash);
  }
  return out;
}

static JSValue JsGithubParsePulls(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string payload;
  if (!ArgText(ctx, argc, argv, 0, payload)) return JsException();
  GithubPullsPayload parsed = ParseGithubPullsText(payload);
  JSValue out = JS_NewObject(ctx);
  if (parsed.has_repo) SetText(ctx, out, "repo", parsed.repo);
  JSValue pulls = JS_NewArray(ctx);
  for (size_t i = 0; i < parsed.pulls.size(); i++) {
    const GithubPullRow &row = parsed.pulls[i];
    JSValue pull = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, pull, "number", JS_NewInt32(ctx, row.number));
    SetText(ctx, pull, "head", row.head);
    SetText(ctx, pull, "base", row.base);
    JS_SetPropertyStr(ctx, pull, "draft", JS_NewBool(ctx, row.draft));
    JS_SetPropertyUint32(ctx, pulls, (uint32_t)i, pull);
  }
  JS_SetPropertyStr(ctx, out, "pulls", pulls);
  return out;
}

static JSValue JsGithubParseIssues(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string payload;
  if (!ArgText(ctx, argc, argv, 0, payload)) return JsException();
  GithubIssuesPayload parsed = ParseGithubIssuesText(payload);
  JSValue out = JS_NewObject(ctx);
  if (parsed.has_repo) SetText(ctx, out, "repo", parsed.repo);
  JSValue issues = JS_NewArray(ctx);
  for (size_t i = 0; i < parsed.issues.size(); i++) {
    const GithubIssueRow &row = parsed.issues[i];
    JSValue issue = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, issue, "number", JS_NewInt32(ctx, row.number));
    SetText(ctx, issue, "title", row.title);
    SetText(ctx, issue, "author", row.author);
    JS_SetPropertyStr(ctx, issue, "labels", NewTextArray(ctx, row.labels));
    SetText(ctx, issue, "url", row.url);
    JS_SetPropertyStr(ctx, issue, "updatedAt", JS_NewInt64(ctx, row.updated_at));
    JS_SetPropertyStr(ctx, issue, "updated_at", JS_NewInt64(ctx, row.updated_at));
    JS_SetPropertyUint32(ctx, issues, (uint32_t)i, issue);
  }
  JS_SetPropertyStr(ctx, out, "issues", issues);
  return out;
}

static JSValue JsGithubParsePlan(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string payload;
  if (!ArgText(ctx, argc, argv, 0, payload)) return JsException();
  return NewTextArray(ctx, ParseGithubPlanText(payload));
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

const FnEntry kGitFns[] = {
  {"parseStatus", JsGitParseStatus, 1},
  {"parseBranches", JsGitParseBranches, 1},
  {"parseCommits", JsGitParseCommits, 1},
  {"parseStashes", JsGitParseStashes, 1},
};

const FnEntry kGithubFns[] = {
  {"parsePulls", JsGithubParsePulls, 1},
  {"parse_pulls", JsGithubParsePulls, 1},
  {"parseIssues", JsGithubParseIssues, 1},
  {"parse_issues", JsGithubParseIssues, 1},
  {"parsePlan", JsGithubParsePlan, 1},
  {"parse_plan", JsGithubParsePlan, 1},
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
  JsValue global(ctx, JS_GetGlobalObject(ctx));
  JsValue redactor(ctx, JS_NewObject(ctx));
  JsValue commands(ctx, JS_NewObject(ctx));
  JsValue editor(ctx, JS_NewObject(ctx));
  JsValue git(ctx, JS_NewObject(ctx));
  JsValue github(ctx, JS_NewObject(ctx));
  bool ok = SetFunctions(ctx, commands.get(), kCommandsFns) && SetFunctions(ctx, editor.get(), kEditorFns) &&
            SetFunctions(ctx, git.get(), kGitFns) && SetFunctions(ctx, github.get(), kGithubFns);
  JS_SetPropertyStr(ctx, redactor.get(), "commands", commands.Release());
  JS_SetPropertyStr(ctx, redactor.get(), "editor", editor.Release());
  JS_SetPropertyStr(ctx, redactor.get(), "git", git.Release());
  JS_SetPropertyStr(ctx, redactor.get(), "github", github.Release());
  JS_SetPropertyStr(ctx, global.get(), "redactor", redactor.Release());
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
