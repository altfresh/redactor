#include "UmkaHostApi.hpp"
#include "Basics/JsRegex.hpp"
#include "cJSON.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

// json.um and regex.um: reading data and testing text, for plugins that need
// neither a permission nor the editor. Both are plain functions of their
// arguments (no state between calls).

namespace {

const char *ParamText(UmkaStackSlot *params, int index)
{
  const char *s = (const char *)umkaGetParam(params, index)->ptrVal;
  return s ? s : "";
}

void ReturnText(UmkaStackSlot *params, UmkaStackSlot *result, const std::string &text)
{
  umkaGetResult(params, result)->ptrVal = umkaMakeStr(umkaGetInstance(result), text.c_str());
}

// ---------------------------------------------------------------- json.um

// The value at `path` ("a.b[2].c", or "" for the whole text) in `root`, or
// nullptr. A key is a run of characters other than '.' and '['; [n] indexes an array.
const cJSON *JsonFind(const cJSON *root, std::string_view path)
{
  const cJSON *at = root;
  size_t i = 0;
  while (at && i < path.size()) {
    if (path[i] == '.') {
      i++;
    } else if (path[i] == '[') {
      size_t close = path.find(']', i);
      if (close == std::string_view::npos || close == i + 1) return nullptr;
      long index = 0;
      for (size_t k = i + 1; k < close; k++) {
        if (path[k] < '0' || path[k] > '9' || index > 100000000) return nullptr;
        index = index * 10 + (path[k] - '0');
      }
      if (!cJSON_IsArray(at)) return nullptr;
      at = cJSON_GetArrayItem(at, (int)index);
      i = close + 1;
    } else {
      size_t end = path.find_first_of(".[", i);
      if (end == std::string_view::npos) end = path.size();
      if (!cJSON_IsObject(at)) return nullptr;
      at = cJSON_GetObjectItemCaseSensitive(at, std::string(path.substr(i, end - i)).c_str());
      i = end;
    }
  }
  return at;
}

// Parses `text` (all of it) and gives the value at `path` to `use`; false if
// the text isn't JSON or has nothing there.
template <class Use>
bool WithJson(const char *text, const char *path, Use use)
{
  const char *end = nullptr;
  cJSON *root = cJSON_ParseWithOpts(text, &end, 1);
  if (!root) return false;
  const cJSON *value = JsonFind(root, path);
  bool found = value != nullptr;
  if (found) use(*value);
  cJSON_Delete(root);
  return found;
}

void Umka_JsonValid(UmkaStackSlot *params, UmkaStackSlot *result)
{
  cJSON *root = cJSON_ParseWithOpts(ParamText(params, 0), nullptr, 1);
  umkaGetResult(params, result)->intVal = root ? 1 : 0;
  cJSON_Delete(root);
}

void Umka_JsonHas(UmkaStackSlot *params, UmkaStackSlot *result)
{
  umkaGetResult(params, result)->intVal = WithJson(ParamText(params, 0), ParamText(params, 1), [](const cJSON &) {}) ? 1 : 0;
}

void Umka_JsonGetStr(UmkaStackSlot *params, UmkaStackSlot *result)
{
  std::string text;
  WithJson(ParamText(params, 0), ParamText(params, 1), [&](const cJSON &value) {
    if (cJSON_IsString(&value) && value.valuestring) {
      text = value.valuestring;
    } else if (cJSON_IsNumber(&value)) {
      char buffer[64];
      if (value.valuedouble == std::floor(value.valuedouble) && std::fabs(value.valuedouble) < 1e15) {
        snprintf(buffer, sizeof(buffer), "%lld", (long long)value.valuedouble);
      } else {
        snprintf(buffer, sizeof(buffer), "%.15g", value.valuedouble);
      }
      text = buffer;
    } else if (cJSON_IsBool(&value)) {
      text = cJSON_IsTrue(&value) ? "true" : "false";
    }
  });
  ReturnText(params, result, text);
}

void Umka_JsonGetInt(UmkaStackSlot *params, UmkaStackSlot *result)
{
  long long number = umkaGetParam(params, 2)->intVal;
  WithJson(ParamText(params, 0), ParamText(params, 1), [&](const cJSON &value) {
    if (cJSON_IsNumber(&value)) number = (long long)value.valuedouble;
  });
  umkaGetResult(params, result)->intVal = number;
}

void Umka_JsonGetReal(UmkaStackSlot *params, UmkaStackSlot *result)
{
  double number = umkaGetParam(params, 2)->realVal;
  WithJson(ParamText(params, 0), ParamText(params, 1), [&](const cJSON &value) {
    if (cJSON_IsNumber(&value)) number = value.valuedouble;
  });
  umkaGetResult(params, result)->realVal = number;
}

void Umka_JsonGetBool(UmkaStackSlot *params, UmkaStackSlot *result)
{
  bool flag = umkaGetParam(params, 2)->intVal != 0;
  WithJson(ParamText(params, 0), ParamText(params, 1), [&](const cJSON &value) {
    if (cJSON_IsBool(&value)) flag = cJSON_IsTrue(&value);
  });
  umkaGetResult(params, result)->intVal = flag ? 1 : 0;
}

void Umka_JsonGetLen(UmkaStackSlot *params, UmkaStackSlot *result)
{
  long long length = -1;
  WithJson(ParamText(params, 0), ParamText(params, 1), [&](const cJSON &value) {
    if (cJSON_IsArray(&value) || cJSON_IsObject(&value)) length = cJSON_GetArraySize(&value);
  });
  umkaGetResult(params, result)->intVal = length;
}

// ---------------------------------------------------------------- regex.um

void Umka_RegexTest(UmkaStackSlot *params, UmkaStackSlot *result)
{
  JsRegex regex(ParamText(params, 0), umkaGetParam(params, 2)->intVal != 0, false);
  bool hit = regex.Ok() && !regex.FindAll(ParamText(params, 1)).empty();
  umkaGetResult(params, result)->intVal = hit ? 1 : 0;
}

void Umka_RegexValid(UmkaStackSlot *params, UmkaStackSlot *result)
{
  JsRegex regex(ParamText(params, 0), false, false);
  umkaGetResult(params, result)->intVal = regex.Ok() ? 1 : 0;
}

} // namespace

namespace UmkaHostApi {

bool RegisterJsonModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("json.um",
      "fn __json_valid*(text: str): bool\n"
      "fn __json_has*(text: str, path: str): bool\n"
      "fn __json_get_str*(text: str, path: str): str\n"
      "fn __json_get_int*(text: str, path: str, fallback: int): int\n"
      "fn __json_get_real*(text: str, path: str, fallback: real): real\n"
      "fn __json_get_bool*(text: str, path: str, fallback: bool): bool\n"
      "fn __json_get_len*(text: str, path: str): int\n"
      "fn isValid*(text: str): bool { return __json_valid(text) }\n"
      "fn has*(text: str, path: str): bool { return __json_has(text, path) }\n"
      "fn getStr*(text: str, path: str): str { return __json_get_str(text, path) }\n"
      "fn getInt*(text: str, path: str, fallback: int): int { return __json_get_int(text, path, fallback) }\n"
      "fn getReal*(text: str, path: str, fallback: real): real { return __json_get_real(text, path, fallback) }\n"
      "fn getBool*(text: str, path: str, fallback: bool): bool { return __json_get_bool(text, path, fallback) }\n"
      "fn getLen*(text: str, path: str): int { return __json_get_len(text, path) }\n");
  ok = runner.AddFunc("__json_valid", &Umka_JsonValid) && ok;
  ok = runner.AddFunc("__json_has", &Umka_JsonHas) && ok;
  ok = runner.AddFunc("__json_get_str", &Umka_JsonGetStr) && ok;
  ok = runner.AddFunc("__json_get_int", &Umka_JsonGetInt) && ok;
  ok = runner.AddFunc("__json_get_real", &Umka_JsonGetReal) && ok;
  ok = runner.AddFunc("__json_get_bool", &Umka_JsonGetBool) && ok;
  ok = runner.AddFunc("__json_get_len", &Umka_JsonGetLen) && ok;
  return ok;
}

bool RegisterRegexModule(UmkaRunner &runner)
{
  bool ok = runner.AddModule("regex.um",
      "fn __regex_test*(pattern: str, text: str, ignoreCase: bool): bool\n"
      "fn __regex_valid*(pattern: str): bool\n"
      "fn test*(pattern: str, text: str, ignoreCase: bool): bool { return __regex_test(pattern, text, ignoreCase) }\n"
      "fn isValid*(pattern: str): bool { return __regex_valid(pattern) }\n");
  ok = runner.AddFunc("__regex_test", &Umka_RegexTest) && ok;
  ok = runner.AddFunc("__regex_valid", &Umka_RegexValid) && ok;
  return ok;
}

} // namespace UmkaHostApi
