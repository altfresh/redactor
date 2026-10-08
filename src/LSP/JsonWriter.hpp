#pragma once

#include "cJSON.h"
#include <optional>
#include <string>
#include <vector>
#include "Basics/TempStringBuf.hpp"

// `item` as JSON text, compact unless `formatted`; nullopt if cJSON can't print it
// (out of memory). Frees cJSON's buffer, so callers never hold a raw char *.
inline auto JsonPrint(const cJSON *item, bool formatted = false) -> std::optional<std::string>
{
  char *json = formatted ? cJSON_Print(item) : cJSON_PrintUnformatted(item);
  if (!json) return std::nullopt;
  std::string result(json);
  cJSON_free(json);
  return result;
}

struct JsonWriter
{
  bool has_key = false;
  cJSON *root = nullptr;
  std::vector<cJSON*> stack;
  TempStringBuf current_key;

  JsonWriter();
  ~JsonWriter();

  /* Don't copy it, ever, pass by reference only. */
  JsonWriter(const JsonWriter &) = delete;
  JsonWriter &operator=(const JsonWriter &) = delete;
  
  /* In array contexts */
  auto BeginArray() -> void;
  auto BeginObject() -> void;

  auto EndObject() -> void;
  auto EndArray() -> void;

  auto Key(std::string_view string) -> JsonWriter&;

  auto String(std::string_view string) -> void;
  auto Number(double value) -> void;
  auto Bool(bool value) -> void;
  auto Null() -> void;
  // A value given as JSON text, complete; null if it doesn't parse.
  auto Raw(std::string_view json) -> void;
  auto AnotherWriter(const JsonWriter &other) -> void;

  inline
  auto ToString() const -> std::string
  {
    return JsonPrint(root).value_or("");
  }

  /* returns an owned cJSON object */
  inline
  auto ToCJson() const -> cJSON*
  {
    return cJSON_Duplicate(root, cJSON_True);
  }

  inline
  auto IsEmpty() const -> bool
  {
    return root == nullptr || cJSON_GetArraySize(root) == 0;
  }
};