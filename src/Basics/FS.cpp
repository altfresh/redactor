#include "FS.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>

namespace FS
{

auto ResolveVirtualPath(std::filesystem::path path) -> std::string
{
  return std::filesystem::canonical(path).string();
}

bool IsDir(std::string_view path)
{
  std::error_code ec;
  return std::filesystem::is_directory(path, ec);
}

auto ListDir(std::string_view path) -> std::vector<Entry>
{
  std::vector<Entry> entries;
  std::error_code ec;

  for (const auto &entry : std::filesystem::directory_iterator(path, ec)) {
    if (ec) break;
    std::error_code entry_ec;
    if (entry.is_symlink(entry_ec)) {
      continue;
    }

    entries.push_back(Entry{
      .path = entry.path().string(),
      .is_dir = entry.is_directory(entry_ec)
    });
  }

  return entries;
}

auto ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>>
{
  std::string _path{path};
  std::vector<U8> result;
  FILE *file = fopen(_path.c_str(), "rb");
  if (!file) {
    return std::nullopt;
  }

  fseek(file, 0, SEEK_END);
  result.resize(ftell(file));
  fseek(file, 0, SEEK_SET);

  fread(result.data(), 1, result.size(), file);
  fclose(file);

  return std::move(result);
}

auto ReadRawFileString(std::string_view path) -> std::optional<std::string>
{
  std::string _path{path};
  std::string result;
  FILE *file = fopen(_path.c_str(), "rb");
  if (!file) {
    return std::nullopt;
  }

  fseek(file, 0, SEEK_END);
  result.resize(ftell(file));
  fseek(file, 0, SEEK_SET);

  fread(result.data(), 1, result.size(), file);
  fclose(file);

  return std::move(result);
}

bool WriteRawFile(std::string_view path, std::span<U8> span)
{
  std::string _path{path};
  FILE *file = fopen(_path.c_str(), "wb");
  if (!file) {
    return false;
  }

  size_t written = fwrite(span.data(), 1, span.size(), file);
  int close_res = fclose(file);

  return (written == span.size()) && (close_res == 0);
}

/* TODO: Remove this wrapper */
auto GetExtension(std::string_view path) -> std::string
{
  std::filesystem::path p(path);
  return p.extension().string();
}

auto GetFileName(std::string_view path) -> std::string
{
  std::filesystem::path p(path);
  return p.filename().string();
}

}
