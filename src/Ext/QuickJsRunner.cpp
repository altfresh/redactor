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
  JsValue exception(ctx, JS_GetException(ctx));
  std::string text;
  JsCString message(ctx, exception.get());
  if (message) text = message.view();
  if (JS_IsError(ctx, exception.get())) {
    JsValue stack(ctx, JS_GetPropertyStr(ctx, exception.get(), "stack"));
    if (JS_IsString(stack.get())) {
      JsCString frames(ctx, stack.get());
      if (frames && !frames.view().empty()) {
        text += '\n';
        text += frames.view();
      }
    }
  }
  if (text.empty()) text = "runtime error";
  return text;
}

// console.log(...): each argument as text, space-separated, to the log.
static JSValue ConsoleLog(JSContext *ctx, JSValueConst, int argc, JSValueConst *argv)
{
  std::string line;
  for (int i = 0; i < argc; i++) {
    if (i > 0) line += ' ';
    JsCString s(ctx, argv[i]);
    line += s.view();
  }
  Doctor::LogInfo("%s", line.c_str());
  return JsUndefined();
}

void QuickJsRunner::ArmDeadline()
{
  deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(max_script_ms);
}

bool QuickJsRunner::Init(const std::string &name)
{
  plugin_name = name;
  rt.Reset(JS_NewRuntime());
  if (!rt) {
    last_error = "JS_NewRuntime failed";
    return false;
  }
  JS_SetMemoryLimit(rt, 64 * 1024 * 1024);
  JS_SetInterruptHandler(rt, QuickJsInterrupt, this);
  ctx.Reset(JS_NewContext(rt));
  if (!ctx) {
    last_error = "JS_NewContext failed";
    return false;
  }

  JsValue global(ctx, JS_GetGlobalObject(ctx));
  JsValue console(ctx, JS_NewObject(ctx));
  JS_SetPropertyStr(ctx, console.get(), "log", JS_NewCFunction(ctx, ConsoleLog, "log", 1));
  JS_SetPropertyStr(ctx, global.get(), "console", console.Release());
  return true;
}

bool QuickJsRunner::LoadScript(const std::string &file_name, const std::string &source)
{
  if (!ctx) {
    last_error = "QuickJS context not initialized";
    return false;
  }
  ArmDeadline();
  JsValue result(ctx, JS_Eval(ctx, source.data(), source.size(), file_name.c_str(), JS_EVAL_TYPE_GLOBAL));
  if (result.IsException()) {
    last_error = TakeException(ctx);
    return false;
  }
  return RunPendingJobs();
}

bool QuickJsRunner::HasEntry(const std::string &fn_name) const
{
  if (!ctx) return false;
  JsValue global(ctx, JS_GetGlobalObject(ctx));
  JsValue fn(ctx, JS_GetPropertyStr(ctx, global.get(), fn_name.c_str()));
  return JS_IsFunction(ctx, fn.get());
}

bool QuickJsRunner::CallEntryWithStrArgs(const std::string &fn_name, const std::vector<std::string> &args)
{
  if (!ctx) {
    last_error = "QuickJS context not initialized";
    return false;
  }
  JsValue global(ctx, JS_GetGlobalObject(ctx));
  JsValue fn(ctx, JS_GetPropertyStr(ctx, global.get(), fn_name.c_str()));
  if (!JS_IsFunction(ctx, fn.get())) {
    last_error = "function not found: " + fn_name;
    return false;
  }

  std::vector<JsValue> arg_values;
  std::vector<JSValue> argv;
  for (const std::string &arg : args) {
    arg_values.emplace_back(ctx, JS_NewStringLen(ctx, arg.data(), arg.size()));
    argv.push_back(arg_values.back().get());
  }

  ArmDeadline();
  JsValue result(ctx, JS_Call(ctx, fn.get(), global.get(), (int)argv.size(), argv.data()));
  bool ok = !result.IsException();
  if (!ok) last_error = TakeException(ctx);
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
  JsValue global(ctx, JS_GetGlobalObject(ctx));
  JsValue value(ctx, JS_GetPropertyStr(ctx, global.get(), name.c_str()));
  std::string text;
  if (JS_IsString(value.get())) {
    JsCString s(ctx, value.get());
    text = s.view();
  }
  return text;
}
