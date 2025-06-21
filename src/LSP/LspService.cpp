#include "LspService.hpp"
#include <unordered_map>

auto _LspServiceLaunchOrGet(LspService &service, const std::string &ext, const LspLaunch &launch) -> LspClient&
{
  auto it = service._clients.find(launch.name);
  if (it != service._clients.end()) {
    return it->second; // Return existing client
  }

  // Create a new client if it doesn't exist
  service._clients.emplace(launch.name, std::move(LspClient(launch.args)));
  auto &client = service._clients.at(launch.name);
  client.language_id = launch.lang_ids.at(ext);
  return client;
}

std::string _LspServiceGetExtension(const std::string &path)
{
  auto pos = path.find_last_of('.');
  if (pos == std::string::npos || pos == path.size() - 1) {
    return "";
  }
  return path.substr(pos + 1);
}

auto LspService::GetClient(const std::string &path) -> LspClient*
{
  auto ext = _LspServiceGetExtension(path);
  if (ext.empty()) {
    return nullptr; // No extension found
  }

  for (const auto &launch : this->_launch) {
    auto ext_iter = std::find(launch.exts.begin(), launch.exts.end(), ext);
    if (ext_iter != launch.exts.end()) {
      // If the extension matches, we can return the client
      return &_LspServiceLaunchOrGet(*this, *ext_iter, launch);
    }
  }

  auto it = this->_clients.find(ext);
  if (it == this->_clients.end()) {
    return nullptr; // No LSP client registered for extension
  }

  return &it->second;
}