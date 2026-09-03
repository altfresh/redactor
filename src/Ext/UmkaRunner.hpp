#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <functional>

struct UmkaRunner {
  std::unordered_map<std::string, std::function<bool()>> api_bindings;
  // Parsed functions: name -> list of API calls to execute
  std::unordered_map<std::string, std::vector<std::string>> functions;

  void RegisterAPI(const std::string &name, std::function<bool()> fn);
  bool LoadScript(const std::string &source);
  bool CallFunction(const std::string &name);
};
