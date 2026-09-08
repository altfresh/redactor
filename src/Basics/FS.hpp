#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <cstddef>
#include <vector>
#include <string>

#include "Basics/Types.hpp"

namespace FS
{

struct Entry
{
  std::string path;
  bool is_dir;
};

struct EntryList
{
  Entry *entries;
  size_t count;
};

auto ResolveVirtualPath(std::filesystem::path path) -> std::string;
bool IsDir(std::string_view path);
auto ListDir(std::string_view path) -> std::vector<Entry>;
void EntryListFree(EntryList *list);

auto ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>>;
auto ReadRawFileString(std::string_view path) -> std::optional<std::string>;
bool WriteRawFile(std::string_view path, std::span<U8> data);

auto GetFileName(std::string_view path) -> std::string;
auto GetFileModTime(std::string_view path) -> std::optional<std::filesystem::file_time_type>;
};
