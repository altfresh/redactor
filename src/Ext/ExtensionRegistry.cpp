#include "ExtensionRegistry.hpp"
#include "Basics/FS.hpp"

void ExtensionRegistry::Register(std::initializer_list<std::string_view> exts, std::unique_ptr<ExtensionAPI> ext)
{
  Register(std::vector<std::string_view>(exts), std::move(ext));
}

void ExtensionRegistry::Register(const std::vector<std::string_view> &exts, std::unique_ptr<ExtensionAPI> ext)
{
  ExtensionAPI *raw = ext.get();
  owned.push_back(std::move(ext));

  if (exts.empty()) {
    fallback = raw;
    return;
  }

  for (auto &e : exts) {
    by_extension[std::string(e)] = raw;
  }
}

auto ExtensionRegistry::FindByPath(std::string_view filename) -> ExtensionAPI *
{
  std::string ext = std::filesystem::path(filename).extension().string();
  auto it = by_extension.find(ext);
  if (it != by_extension.end()) {
    return it->second;
  }
  return fallback;
}
