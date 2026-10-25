#pragma once

#include "Ext/ExtensionAPI.hpp"
#include "Basics/Box.hpp"
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct ExtensionRegistry {
  std::unordered_map<std::string, ExtensionAPI *> by_extension;
  std::vector<Box<ExtensionAPI>> owned;
  ExtensionAPI *fallback = nullptr;

  void Register(std::initializer_list<std::string_view> exts, Box<ExtensionAPI> ext);
  void Register(const std::vector<std::string_view> &exts, Box<ExtensionAPI> ext);
  auto FindByPath(std::string_view filename) -> ExtensionAPI *;
};
