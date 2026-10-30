#pragma once

#include "Basics/Owned.hpp"

// quickjs.h is vendored and reached through -iquote, so our -Wpedantic and
// -Wextra apply to it. Its macros (JS_UNDEFINED, JS_MKVAL) are compound
// literals and its inline helpers take ctx only for API shape. Silence those
// two diagnostics for this header only; everything else stays on.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
#include "quickjs.h"

// Callers use these instead of JS_UNDEFINED / JS_EXCEPTION: those macros are
// compound literals, and expanding them outside this header would warn.
inline JSValue JsUndefined() { return JS_UNDEFINED; }
inline JSValue JsException() { return JS_EXCEPTION; }
#include <string_view>
#include <utility>

using JsRuntimeOwned = Owned<JSRuntime *, JS_FreeRuntime>;
using JsContextOwned = Owned<JSContext *, JS_FreeContext>;

// A reference to a JSValue. Freeing it takes its context, so it keeps that
// context, which must outlive it (declare a JsContextOwned before any JsValue).
struct JsValue
{
  JSContext *ctx = nullptr;
  JSValue value = JsUndefined();

  JsValue() = default;
  JsValue(JSContext *c, JSValue v) : ctx(c), value(v) {}
  ~JsValue() { if (ctx) JS_FreeValue(ctx, value); }

  JsValue(const JsValue &) = delete;
  JsValue &operator=(const JsValue &) = delete;

  JsValue(JsValue &&other) noexcept
    : ctx(std::exchange(other.ctx, nullptr)), value(std::exchange(other.value, JsUndefined())) {}
  JsValue &operator=(JsValue &&other) noexcept {
    if (this != &other) {
      if (ctx) JS_FreeValue(ctx, value);
      ctx = std::exchange(other.ctx, nullptr);
      value = std::exchange(other.value, JsUndefined());
    }
    return *this;
  }

  JSValue get() const { return value; }
  bool IsException() const { return JS_IsException(value); }
  bool IsUndefined() const { return JS_IsUndefined(value); }

  // Gives the reference up, for a call that takes it over (JS_SetPropertyStr,
  // a C function's return value).
  JSValue Release() {
    ctx = nullptr;
    return std::exchange(value, JsUndefined());
  }
};

// The UTF-8 text of a value (JS_ToCStringLen), freed with its context. Null
// when the conversion failed (an exception is then pending).
struct JsCString
{
  JSContext *ctx;
  size_t size = 0; // before str: str's initializer sets it
  const char *str = nullptr;

  JsCString(JSContext *c, JSValueConst v) : ctx(c), str(JS_ToCStringLen(c, &size, v)) {}
  ~JsCString() { if (str) JS_FreeCString(ctx, str); }

  JsCString(const JsCString &) = delete;
  JsCString &operator=(const JsCString &) = delete;

  explicit operator bool() const { return str != nullptr; }
  std::string_view view() const { return str ? std::string_view(str, size) : std::string_view(); }
};

#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
