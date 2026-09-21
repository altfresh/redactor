#pragma once

#include "Ext/ExtensionAPI.hpp"
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct ExtensionRegistry {
  std::unordered_map<std::string, ExtensionAPI *> by_extension;
  std::vector<std::unique_ptr<ExtensionAPI>> owned;
  ExtensionAPI *fallback = nullptr;

  void Register(std::initializer_list<std::string_view> exts, std::unique_ptr<ExtensionAPI> ext);
  void Register(const std::vector<std::string_view> &exts, std::unique_ptr<ExtensionAPI> ext);
  auto FindByPath(std::string_view filename) -> ExtensionAPI *;
};
