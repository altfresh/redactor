#pragma once

#include "LspClient.hpp"
#include <memory>
#include <unordered_map>
#include <vector>

struct LspLaunch
{
  std::string name; 
  std::unordered_map<std::string, std::string> lang_ids;
  std::vector<std::string> args;
};

struct LspService
{
  std::vector<LspLaunch> _launch;
  std::unordered_map<std::string, std::unique_ptr<LspClient>> _clients;

  LspService(std::vector<LspLaunch> launch) : _launch(launch) {}

  auto GetClient(const std::string &path) -> LspClient*;
  auto Update() -> void
  {
    for (auto &pair : _clients) {
      pair.second->Update();
    }
  }
};