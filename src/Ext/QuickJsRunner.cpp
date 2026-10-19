#include "QuickJsRunner.hpp"
#include "Doctor/Doctor.hpp"
#include "quickjs.h"

static int QuickJsInterrupt(JSRuntime *, void *opaque)
{
  auto *self = static_cast<QuickJsRunner *>(opaque);
  return std::chrono::steady_clock::now() > self->deadline ? 1 : 0;
}

// The exception just thrown, as text ("Error: bad" then its stack, when it
// has one); clears it.
static std::string TakeException(JSContext *ctx)
{
  JSValue exception = JS_GetException(ctx);
  std::string text;
  const char *message = JS_ToCString(ctx, exception);
  if (message) text = message;
  JS_FreeCString(ctx, message);
  if (JS_IsError(ctx, exception)) {
    JSValue stack = JS_GetPropertyStr(ctx, exception, "stack");
    if (JS_IsString(stack)) {
      const char *frames = JS_ToCString(ctx, stack);
      if (frames && *frames) {
        text += '\n';
        text += frames;
      }
      JS_FreeCString(ctx, frames);
    }
    JS_FreeValue(ctx, stack);
  }
  if (text.empty()) text = "runtime error";
  JS_FreeValue(ctx, exception);
  return text;
}

// console.log(...): each argument as text, space-separated, to the log.
static JSValue ConsoleLog(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string line;
  for (int i = 0; i < argc; i++) {
    if (i > 0) line += ' ';
    const char *s = JS_ToCString(ctx, argv[i]);
    if (s) line += s;
    JS_FreeCString(ctx, s);
  }
  Doctor::LogInfo("%s", line.c_str());
  return JS_UNDEFINED;
}

QuickJsRunner::~QuickJsRunner()
{
  if (ctx) JS_FreeContext(ctx);
  if (rt) JS_FreeRuntime(rt);
}

void QuickJsRunner::ArmDeadline()
{
  deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(max_script_ms);
}

bool QuickJsRunner::Init(const std::string &name)
{
  plugin_name = name;
  rt = JS_NewRuntime();
  if (!rt) {
    last_error = "JS_NewRuntime failed";
    return false;
  }
  JS_SetMemoryLimit(rt, 64 * 1024 * 1024);
  JS_SetInterruptHandler(rt, QuickJsInterrupt, this);
  ctx = JS_NewContext(rt);
  if (!ctx) {
    last_error = "JS_NewContext failed";
    return false;
  }

  JSValue global = JS_GetGlobalObject(ctx);
  JSValue console = JS_NewObject(ctx);
  JS_SetPropertyStr(ctx, console, "log", JS_NewCFunction(ctx, ConsoleLog, "log", 1));
  JS_SetPropertyStr(ctx, global, "console", console);
  JS_FreeValue(ctx, global);
  return true;
}

bool QuickJsRunner::LoadScript(const std::string &file_name, const std::string &source)
{
  if (!ctx) {
    last_error = "QuickJS context not initialized";
    return false;
  }
  ArmDeadline();
  JSValue result = JS_Eval(ctx, source.data(), source.size(), file_name.c_str(), JS_EVAL_TYPE_GLOBAL);
  if (JS_IsException(result)) {
    last_error = TakeException(ctx);
    return false;
  }
  JS_FreeValue(ctx, result);
  return RunPendingJobs();
}

bool QuickJsRunner::HasEntry(const std::string &fn_name) const
{
  if (!ctx) return false;
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue fn = JS_GetPropertyStr(ctx, global, fn_name.c_str());
  bool is_fn = JS_IsFunction(ctx, fn);
  JS_FreeValue(ctx, fn);
  JS_FreeValue(ctx, global);
  return is_fn;
}

bool QuickJsRunner::CallEntryWithStrArgs(const std::string &fn_name, const std::vector<std::string> &args)
{
  if (!ctx) {
    last_error = "QuickJS context not initialized";
    return false;
  }
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue fn = JS_GetPropertyStr(ctx, global, fn_name.c_str());
  if (!JS_IsFunction(ctx, fn)) {
    last_error = "function not found: " + fn_name;
    JS_FreeValue(ctx, fn);
    JS_FreeValue(ctx, global);
    return false;
  }

  std::vector<JSValue> argv;
  for (const std::string &arg : args) argv.push_back(JS_NewStringLen(ctx, arg.data(), arg.size()));

  ArmDeadline();
  JSValue result = JS_Call(ctx, fn, global, (int)argv.size(), argv.data());
  bool ok = !JS_IsException(result);
  if (!ok) last_error = TakeException(ctx);
  JS_FreeValue(ctx, result);
  for (JSValue &v : argv) JS_FreeValue(ctx, v);
  JS_FreeValue(ctx, fn);
  JS_FreeValue(ctx, global);
  return ok && RunPendingJobs();
}

bool QuickJsRunner::CallEntry(const std::string &fn_name)
{
  return CallEntryWithStrArgs(fn_name, {});
}

bool QuickJsRunner::RunPendingJobs()
{
  while (true) {
    JSContext *job_ctx = nullptr;
    int rc = JS_ExecutePendingJob(rt, &job_ctx);
    if (rc == 0) return true;
    if (rc < 0) {
      last_error = TakeException(job_ctx);
      return false;
    }
  }
}

std::string QuickJsRunner::GetGlobalString(const std::string &name) const
{
  if (!ctx) return "";
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue value = JS_GetPropertyStr(ctx, global, name.c_str());
  std::string text;
  if (JS_IsString(value)) {
    const char *s = JS_ToCString(ctx, value);
    if (s) text = s;
    JS_FreeCString(ctx, s);
  }
  JS_FreeValue(ctx, value);
  JS_FreeValue(ctx, global);
  return text;
}
