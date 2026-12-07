#pragma once

#include "toml.h"
#include "Basics/Owned.hpp"
#include <cstdlib>
#include <optional>
#include <string>

// A string toml-c allocated, freed with it.
using TomlRawString = Owned<char *, [](char *p) { free(p); }>;

// toml-c hands out each string as a malloc'd copy for the caller to free. These
// copy it into a std::string and free it; nullopt where there's no string.
inline auto TomlString(toml_value_t value) -> std::optional<std::string>
{
  if (!value.ok || !value.u.s) return std::nullopt;
  TomlRawString raw(value.u.s);
  return std::string(raw.get());
}

inline auto TomlString(const toml_table_t *table, const char *key) -> std::optional<std::string>
{
  return TomlString(toml_table_string(table, key));
}

inline auto TomlString(const toml_array_t *array, int index) -> std::optional<std::string>
{
  return TomlString(toml_array_string(array, index));
}

inline auto TomlBool(const toml_table_t *table, const char *key) -> std::optional<bool>
{
  toml_value_t value = toml_table_bool(table, key);
  if (!value.ok) return std::nullopt;
  return value.u.b;
}

inline auto TomlBool(const toml_array_t *array, int index) -> std::optional<bool>
{
  toml_value_t value = toml_array_bool(array, index);
  if (!value.ok) return std::nullopt;
  return value.u.b;
}

// A document from toml_parse, freed (with every table and array it handed out)
// when this goes.
struct TomlDoc
{
  toml_table_t *table;

  explicit TomlDoc(toml_table_t *parsed) : table(parsed) {}
  ~TomlDoc() { if (table) toml_free(table); }

  TomlDoc(const TomlDoc &) = delete;
  TomlDoc &operator=(const TomlDoc &) = delete;
};
