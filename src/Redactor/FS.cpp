#include "FS.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>

auto FS_ResolveVirtualPath(std::filesystem::path path) -> std::string
{
  return std::filesystem::canonical(path).string();
}

bool FS_IsDir(std::string_view path)
{
  return std::filesystem::is_directory(path);
}

auto FS_ListDir(std::string_view path) -> std::vector<FsEntry>
{
  std::vector<FsEntry> entries;

  for (const auto &entry : std::filesystem::directory_iterator(path)) {
    entries.push_back(FsEntry{
      .path = entry.path().string(),
      .is_dir = entry.is_directory()
    });
  }

  return entries;
}

auto FS_ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>>
{
  std::string _path{path};
  std::vector<U8> result;
  FILE *file = fopen(_path.c_str(), "rb");
  if (!file) {
    return std::nullopt;
  }

  fseek(file, 0, SEEK_END);
  result.resize(ftell(file)+1);
  fseek(file, 0, SEEK_SET);

  fread(result.data(), 1, result.size()-1, file);
  result[result.size()-1] = '\0';
  fclose(file);

  return result;
}

bool FS_WriteRawFile(std::string_view path, std::span<U8> span)
{
  std::string _path{path};
  FILE *file = fopen(_path.c_str(), "wb");
  if (!file) {
    return false;
  }

  /* TODO: Handle errors */
  fwrite(span.data(), 1, span.size(), file);
  fclose(file);

  return file != NULL;
}

/* TODO: Remove this wrapper */
auto FS_GetExtension(std::string_view path) -> std::string
{
  std::filesystem::path p(path);
  return p.extension().string();
}