#include "LspService.hpp"
#include <unordered_map>
#include "Doctor/Doctor.hpp"
#include "Redactor/FS.hpp"

auto _LspServiceLaunchOrGet(LspService &service, const LspLaunch &launch) -> LspClient*
{
  auto it = service._clients.find(launch.name);
  if (it != service._clients.end()) {
    return it->second.get(); // Return existing client
  }

  // Create a new client if it doesn't exist
  service._clients.emplace(launch.name, std::make_unique<LspClient>(std::move(LspClient(launch.args))));
  return service._clients.at(launch.name).get();
}

auto LspService::GetClient(const std::string &path) -> LspClient*
{
  auto ext = FS::GetExtension(path);
  if (ext.empty()) {
    return nullptr; // No extension found
  }

  for (const auto &launch : this->_launch) {
    if (launch.lang_ids.contains(ext)) {
      // If the extension matches, we can return the client
      auto client = _LspServiceLaunchOrGet(*this, launch);
      client->language_id = launch.lang_ids.at(ext);
      return client;
    }
  }

  return nullptr;
}
