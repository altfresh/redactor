#pragma once

#include "LspClient.hpp"
#include <unordered_map>
#include <vector>

struct LspLaunch
{
  std::string name; 
  std::vector<std::string> exts;
  std::vector<std::string> args;
};

struct LspService
{
  std::vector<LspLaunch> _launch;
  std::unordered_map<std::string, LspClient> _clients;

  LspService(std::vector<LspLaunch> launch) : _launch(launch) {}

  auto GetClient(const std::string &path) -> LspClient*;
  auto Update() -> void
  {
    for (auto &pair : _clients) {
      pair.second.Update();
    }
  }
};