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

// The one language-server launch table the app knows about, shared by
// every LspService instance (the windowed app's and RedactorServer's
// --serve one) so they can't drift apart into two different sets of
// configured language servers.
auto DefaultLspLaunches() -> std::vector<LspLaunch>;