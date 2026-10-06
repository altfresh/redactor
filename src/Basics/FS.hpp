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
// Whether `a` and `b` name the same file, however they're spelled: compared
// absolute, with symlinks and ".." resolved. Works for files that don't
// exist yet (the parts that do are resolved).
bool SamePath(std::string_view a, std::string_view b);
bool IsDir(std::string_view path);
auto ListDir(std::string_view path) -> std::vector<Entry>;
void EntryListFree(EntryList *list);

auto ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>>;
auto ReadRawFileString(std::string_view path) -> std::optional<std::string>;
bool WriteRawFile(std::string_view path, std::span<U8> data);

auto GetFileName(std::string_view path) -> std::string;
auto GetFileModTime(std::string_view path) -> std::optional<std::filesystem::file_time_type>;
};
