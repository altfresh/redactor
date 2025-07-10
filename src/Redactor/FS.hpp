#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <stdbool.h>
#include <stddef.h>
#include "Basics/Defines.hpp"

struct FsEntry
{
  std::string path;
  bool is_dir;
};

struct FsEntryList
{
  FsEntry *entries;
  size_t count;
};

auto FS_ResolveVirtualPath(std::filesystem::path path) -> std::string;
bool FS_IsDir(std::string_view path);
auto FS_ListDir(std::string_view path) -> std::vector<FsEntry>;
void FS_EntryListFree(FsEntryList *list);

auto FS_ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>>;
bool FS_WriteRawFile(std::string_view path, std::span<U8> data);
auto FS_GetExtension(std::string_view path) -> std::string;
