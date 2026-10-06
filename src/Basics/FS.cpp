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

bool SamePath(std::string_view a, std::string_view b)
{
  if (a == b) return true;
  if (a.empty() || b.empty()) return false;
  auto resolve = [](std::string_view path) {
    std::error_code ec;
    std::filesystem::path absolute = std::filesystem::absolute(path, ec);
    if (ec) return std::filesystem::path(path).lexically_normal();
    std::filesystem::path resolved = std::filesystem::weakly_canonical(absolute, ec);
    return ec ? absolute.lexically_normal() : resolved;
  };
  return resolve(a) == resolve(b);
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

  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    return std::nullopt;
  }
  long file_size = ftell(file);
  if (file_size < 0) {
    fclose(file);
    return std::nullopt;
  }
  result.resize((size_t)file_size);
  fseek(file, 0, SEEK_SET);

  size_t read = fread(result.data(), 1, result.size(), file);
  fclose(file);
  result.resize(read);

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

  if (fseek(file, 0, SEEK_END) != 0) {
    fclose(file);
    return std::nullopt;
  }
  long file_size = ftell(file);
  if (file_size < 0) {
    fclose(file);
    return std::nullopt;
  }
  result.resize((size_t)file_size);
  fseek(file, 0, SEEK_SET);

  size_t read = fread(result.data(), 1, result.size(), file);
  fclose(file);
  result.resize(read);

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



auto GetFileName(std::string_view path) -> std::string
{
  std::filesystem::path p(path);
  return p.filename().string();
}

auto GetFileModTime(std::string_view path) -> std::optional<std::filesystem::file_time_type>
{
  std::error_code ec;
  auto time = std::filesystem::last_write_time(path, ec);
  if (ec) {
    return std::nullopt;
  }
  return time;
}

}
