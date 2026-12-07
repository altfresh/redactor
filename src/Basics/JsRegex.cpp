#include "JsRegex.hpp"

#if REDACTOR_QUICKJS
#include "JsValue.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>

// The search budget of one FindAll or Expand call.
static constexpr auto kBudget = std::chrono::milliseconds(500);

// The engine side: one compiled expression, and the text it searches. The
// substitution follows String.prototype.replace's GetSubstitution.
static const char kSource[] = R"JS(
(function(pattern, flags) {
  const re = new RegExp(pattern, flags);
  const sticky = new RegExp(pattern, flags.replace('g', '') + 'y');
  let text = '';
  const digit = (c) => c >= '0' && c <= '9';
  function substitute(m, r) {
    let out = '';
    for (let i = 0; i < r.length; i++) {
      const c = r[i], d = r[i + 1];
      if (c !== '$' || d === undefined) { out += c; continue; }
      if (d === '$') { out += '$'; i++; }
      else if (d === '&') { out += m[0]; i++; }
      else if (d === '`') { out += text.slice(0, m.index); i++; }
      else if (d === "'") { out += text.slice(m.index + m[0].length); i++; }
      else if (digit(d)) {
        let k = +d, len = 1;
        const e = r[i + 2];
        if (e !== undefined && digit(e) && k * 10 + +e < m.length && k * 10 + +e >= 1) { k = k * 10 + +e; len = 2; }
        if (k >= 1 && k < m.length) { out += m[k] === undefined ? '' : m[k]; i += len; }
        else out += c;
      }
      else if (d === '<' && m.groups) {
        const end = r.indexOf('>', i + 2);
        if (end < 0) { out += c; continue; }
        const v = m.groups[r.slice(i + 2, end)];
        out += v === undefined ? '' : v;
        i = end;
      }
      else out += c;
    }
    return out;
  }
  return {
    setText(t) { text = t; },
    findAll(keepEmpty) {
      const out = [];
      re.lastIndex = 0;
      let m;
      while ((m = re.exec(text)) !== null) {
        if (m[0].length === 0) {
          re.lastIndex++;
          if (!keepEmpty) continue;
        }
        out.push(m.index, m[0].length);
      }
      return out;
    },
    expand(pos, r) {
      sticky.lastIndex = pos;
      const m = sticky.exec(text);
      return m === null ? r : substitute(m, r);
    },
  };
})
)JS";

struct JsRegex::Impl
{
  // In this order, so they're freed object first, runtime last.
  JsRuntimeOwned rt;
  JsContextOwned ctx;
  JsValue object;   // what kSource returned
  std::string error;
  bool timed_out = false;
  std::chrono::steady_clock::time_point deadline;

  // The text last handed to the engine: as given, and the UTF-16 index of
  // each of its code units mapped back to a byte offset (plus the end).
  std::string text;
  bool has_text = false;
  std::vector<uint32_t> unit_byte;

  static int Interrupt(JSRuntime *, void *opaque)
  {
    return std::chrono::steady_clock::now() > static_cast<Impl *>(opaque)->deadline;
  }

  // The message of the pending exception, which is cleared.
  std::string TakeException()
  {
    JsValue exception(ctx, JS_GetException(ctx));
    JsCString message(ctx, exception.get());
    return message ? std::string(message.view()) : "error";
  }

  // Calls object.<method>(args...); the result is an exception value on
  // failure (after which timed_out and error are set).
  JsValue Call(const char *method, int argc, JSValue *argv)
  {
    JsValue fn(ctx, JS_GetPropertyStr(ctx, object.get(), method));
    deadline = std::chrono::steady_clock::now() + kBudget;
    JsValue result(ctx, JS_Call(ctx, fn.get(), object.get(), argc, argv));
    if (result.IsException()) {
      error = TakeException();
      timed_out = error.find("interrupted") != std::string::npos;
    }
    return result;
  }

  // Hands `bytes` to the engine, if it isn't the text it already has.
  bool SetText(std::string_view bytes)
  {
    if (has_text && text == bytes) return true;
    std::string clean;  // the same text as valid UTF-8
    clean.reserve(bytes.size());
    unit_byte.clear();
    unit_byte.reserve(bytes.size() + 1);
    size_t i = 0;
    while (i < bytes.size()) {
      unsigned char c = bytes[i];
      size_t len = c < 0x80 ? 1 : (c >= 0xC2 && c < 0xE0) ? 2 : (c >= 0xE0 && c < 0xF0) ? 3 : (c >= 0xF0 && c < 0xF5) ? 4 : 0;
      uint32_t cp = len == 1 ? c : len == 2 ? (c & 0x1F) : len == 3 ? (c & 0x0F) : (c & 0x07);
      bool valid = len != 0 && i + len <= bytes.size();
      for (size_t k = 1; valid && k < len; k++) {
        unsigned char cc = bytes[i + k];
        if ((cc & 0xC0) != 0x80) valid = false;
        cp = (cp << 6) | (cc & 0x3F);
      }
      if (valid && len == 3 && (cp < 0x800 || (cp >= 0xD800 && cp < 0xE000))) valid = false;
      if (valid && len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) valid = false;
      if (!valid) {
        clean += "\xEF\xBF\xBD";
        unit_byte.push_back((uint32_t)i);
        i++;
        continue;
      }
      clean.append(bytes.substr(i, len));
      unit_byte.push_back((uint32_t)i);
      if (cp >= 0x10000) unit_byte.push_back((uint32_t)i);  // the second half of a pair
      i += len;
    }
    unit_byte.push_back((uint32_t)bytes.size());

    JsValue arg(ctx, JS_NewStringLen(ctx, clean.data(), clean.size()));
    JSValue argv = arg.get();
    bool ok = !Call("setText", 1, &argv).IsException();
    text = bytes;
    has_text = ok;
    return ok;
  }
};

JsRegex::JsRegex(std::string_view pattern, bool ignore_case, bool whole_word)
  : impl_(Box<Impl>::Make())
{
  Impl &s = *impl_;
  s.rt.Reset(JS_NewRuntime());
  if (!s.rt) { s.error = "out of memory"; return; }
  JS_SetMemoryLimit(s.rt, 256u * 1024 * 1024);
  JS_SetInterruptHandler(s.rt, Impl::Interrupt, &s);
  s.ctx.Reset(JS_NewContext(s.rt));
  if (!s.ctx) { s.error = "out of memory"; return; }

  std::string source = whole_word ? "\\b(?:" + std::string(pattern) + ")\\b" : std::string(pattern);
  std::string flags = std::string("gm") + (ignore_case ? "i" : "");

  s.deadline = std::chrono::steady_clock::now() + kBudget;
  JsValue factory(s.ctx, JS_Eval(s.ctx, kSource, sizeof(kSource) - 1, "<regex>", JS_EVAL_TYPE_GLOBAL));
  if (factory.IsException()) { s.error = s.TakeException(); return; }
  JsValue pattern_arg(s.ctx, JS_NewStringLen(s.ctx, source.data(), source.size()));
  JsValue flags_arg(s.ctx, JS_NewStringLen(s.ctx, flags.data(), flags.size()));
  JSValue args[2] = {pattern_arg.get(), flags_arg.get()};
  s.object = JsValue(s.ctx, JS_Call(s.ctx, factory.get(), JsUndefined(), 2, args));
  if (s.object.IsException()) {
    s.error = s.TakeException();
    s.object = JsValue();
  }
}

JsRegex::~JsRegex() = default;

bool JsRegex::Ok() const { return impl_->error.empty() || impl_->timed_out; }
const std::string &JsRegex::Error() const { return impl_->error; }
bool JsRegex::TimedOut() const { return impl_->timed_out; }

auto JsRegex::FindAll(std::string_view text, bool keep_empty) -> std::vector<std::pair<size_t, size_t>>
{
  std::vector<std::pair<size_t, size_t>> matches;
  Impl &s = *impl_;
  if (s.object.IsUndefined()) return matches;
  s.timed_out = false;
  s.error.clear();
  if (!s.SetText(text)) return matches;

  JSValue keep = JS_NewBool(s.ctx, keep_empty);
  JsValue list = s.Call("findAll", 1, &keep);
  if (list.IsException()) return matches;
  JsValue length(s.ctx, JS_GetPropertyStr(s.ctx, list.get(), "length"));
  uint32_t count = 0;
  JS_ToUint32(s.ctx, &count, length.get());
  for (uint32_t i = 0; i + 1 < count; i += 2) {
    JsValue a(s.ctx, JS_GetPropertyUint32(s.ctx, list.get(), i));
    JsValue b(s.ctx, JS_GetPropertyUint32(s.ctx, list.get(), i + 1));
    int32_t index = 0, units = 0;
    JS_ToInt32(s.ctx, &index, a.get());
    JS_ToInt32(s.ctx, &units, b.get());
    size_t end_unit = std::min((size_t)index + units, s.unit_byte.size() - 1);
    size_t from = s.unit_byte[std::min((size_t)index, s.unit_byte.size() - 1)], to = s.unit_byte[end_unit];
    if (to > from || keep_empty) matches.push_back({from, to - from});
  }
  return matches;
}

auto JsRegex::Expand(std::string_view text, size_t pos, std::string_view replacement) -> std::string
{
  Impl &s = *impl_;
  if (s.object.IsUndefined() || !s.SetText(text)) return std::string(replacement);
  s.timed_out = false;
  s.error.clear();

  size_t unit = std::lower_bound(s.unit_byte.begin(), s.unit_byte.end(), (uint32_t)pos) - s.unit_byte.begin();
  JsValue replacement_arg(s.ctx, JS_NewStringLen(s.ctx, replacement.data(), replacement.size()));
  JSValue args[2] = {JS_NewInt32(s.ctx, (int32_t)unit), replacement_arg.get()};
  JsValue result = s.Call("expand", 2, args);
  if (result.IsException()) return std::string(replacement);
  JsCString out(s.ctx, result.get());
  return std::string(out ? out.view() : replacement);
}

#else  // !REDACTOR_QUICKJS

// Built without QuickJS (the default on Windows): no regex engine, so every
// pattern reports that and matches nothing; a replacement stays literal.
struct JsRegex::Impl
{
  std::string error = "regular expressions aren't available in this build (built without QuickJS)";
};

JsRegex::JsRegex(std::string_view, bool, bool) : impl_(Box<Impl>::Make()) {}
JsRegex::~JsRegex() = default;

bool JsRegex::Ok() const { return false; }
const std::string &JsRegex::Error() const { return impl_->error; }
bool JsRegex::TimedOut() const { return false; }

auto JsRegex::FindAll(std::string_view, bool) -> std::vector<std::pair<size_t, size_t>> { return {}; }

auto JsRegex::Expand(std::string_view, size_t, std::string_view replacement) -> std::string
{
  return std::string(replacement);
}

#endif
