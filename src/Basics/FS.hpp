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
  bool is_symlink = false;
};

struct EntryList
{
  Entry *entries;
  size_t count;
};

struct IVFS
{
  virtual ~IVFS() = default;
  virtual bool IsDir(std::string_view path) = 0;
  virtual auto ListDir(std::string_view path) -> std::vector<Entry> = 0;
  virtual auto ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>> = 0;
  virtual auto ReadRawFileString(std::string_view path) -> std::optional<std::string> = 0;
  // Up to `length` bytes from `offset` (fewer at the end, none past it);
  // nullopt if the file can't be read.
  virtual auto ReadFileRange(std::string_view path, U64 offset, U64 length) -> std::optional<std::vector<U8>> = 0;
  virtual auto GetFileSize(std::string_view path) -> std::optional<U64> = 0;
  virtual bool WriteRawFile(std::string_view path, std::span<const U8> data) = 0;
  virtual auto GetFileModTime(std::string_view path) -> std::optional<std::filesystem::file_time_type> = 0;
  virtual bool SamePath(std::string_view a, std::string_view b) = 0;

  // The operations below act on the entry itself: a symlink, not what it
  // points to. Each returns "", or why it failed.
  virtual bool Exists(std::string_view path) = 0;
  virtual auto CreateDir(std::string_view path) -> std::string = 0;
  // Neither of these replaces a `to` that exists.
  virtual auto Rename(std::string_view from, std::string_view to) -> std::string = 0;
  virtual auto Copy(std::string_view from, std::string_view to) -> std::string = 0;
  // A folder goes with everything in it.
  virtual auto Remove(std::string_view path) -> std::string = 0;
};

void SetBackend(IVFS *backend);
IVFS *GetBackend();
void ResetBackend();
// Whether files are this machine's (no remote backend set).
bool IsBackendLocal();

// A file's modification time (file clock nanoseconds) and size: cheap to
// read, and changed by any write (or a touch).
struct FileStamp
{
  I64 mtime = 0;
  U64 size = 0;

  bool operator==(const FileStamp &) const = default;
};

namespace Local
{
  // nullopt if there's no such file.
  auto GetFileStamp(std::string_view path) -> std::optional<FileStamp>;
  bool IsDir(std::string_view path);
  auto ListDir(std::string_view path) -> std::vector<Entry>;
  auto ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>>;
  auto ReadRawFileString(std::string_view path) -> std::optional<std::string>;
  auto ReadFileRange(std::string_view path, U64 offset, U64 length) -> std::optional<std::vector<U8>>;
  auto GetFileSize(std::string_view path) -> std::optional<U64>;
  bool WriteRawFile(std::string_view path, std::span<const U8> data);
  // WriteRawFile for a file that holds a secret (a token): on POSIX it is
  // created 0600, readable by its owner alone, whatever the umask.
  bool WritePrivateFile(std::string_view path, std::span<const U8> data);
  // create_directories, then (on POSIX) the last folder becomes 0700. Folders
  // above it keep their permissions. False if either step fails.
  bool CreatePrivateDir(std::string_view path);
  auto GetFileModTime(std::string_view path) -> std::optional<std::filesystem::file_time_type>;
  bool SamePath(std::string_view a, std::string_view b);
  bool Exists(std::string_view path);
  auto CreateDir(std::string_view path) -> std::string;
  auto Rename(std::string_view from, std::string_view to) -> std::string;
  auto Copy(std::string_view from, std::string_view to) -> std::string;
  // Copy, but symlinks (`from`, or inside it) are copied as symlinks instead
  // of as what they point to.
  auto CopyKeepingLinks(std::string_view from, std::string_view to) -> std::string;
  auto Remove(std::string_view path) -> std::string;
}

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
// A piece of a file, without reading the rest of it (see IVFS).
auto ReadFileRange(std::string_view path, U64 offset, U64 length) -> std::optional<std::vector<U8>>;
auto GetFileSize(std::string_view path) -> std::optional<U64>;
bool WriteRawFile(std::string_view path, std::span<const U8> data);

// See IVFS.
bool Exists(std::string_view path);
auto CreateDir(std::string_view path) -> std::string;
auto Rename(std::string_view from, std::string_view to) -> std::string;
auto Copy(std::string_view from, std::string_view to) -> std::string;
auto Remove(std::string_view path) -> std::string;

auto GetFileName(std::string_view path) -> std::string;
auto GetFileModTime(std::string_view path) -> std::optional<std::filesystem::file_time_type>;
};
