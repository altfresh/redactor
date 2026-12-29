#pragma once

#include "Basics/FS.hpp"
#include "Services/RemoteClient.hpp"
#include <optional>
#include <string>
#include <unordered_map>
#include <mutex>

// Remote Virtual File System implementation of FS::IVFS.
// Translates all filesystem queries and modifications into RemoteClient
// RPC calls (fs.*).
struct RemoteVfs : public FS::IVFS
{
  RemoteClient *client = nullptr;
  mutable std::mutex mtx;
  std::unordered_map<std::string, std::vector<U8>> cache;

  RemoteVfs(RemoteClient *c = nullptr);
  ~RemoteVfs() override;

  void SetClient(RemoteClient *c);

  // Where the served folder appears among this machine's absolute paths, for
  // code that makes its paths absolute (the file tree does): what is under
  // `dir` is the served folder's, like a relative path. Empty (the default):
  // every absolute path is this machine's. Set before the first use.
  void SetMount(std::string_view dir);
  std::string mount;

  bool IsDir(std::string_view path) override;
  auto ListDir(std::string_view path) -> std::vector<FS::Entry> override;
  auto ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>> override;
  auto ReadRawFileString(std::string_view path) -> std::optional<std::string> override;
  auto ReadFileRange(std::string_view path, U64 offset, U64 length) -> std::optional<std::vector<U8>> override;
  auto GetFileSize(std::string_view path) -> std::optional<U64> override;
  bool WriteRawFile(std::string_view path, std::span<const U8> data) override;
  auto GetFileModTime(std::string_view path) -> std::optional<std::filesystem::file_time_type> override;
  bool SamePath(std::string_view a, std::string_view b) override;
  bool Exists(std::string_view path) override;
  auto CreateDir(std::string_view path) -> std::string override;
  auto Rename(std::string_view from, std::string_view to) -> std::string override;
  auto Copy(std::string_view from, std::string_view to) -> std::string override;
  auto Remove(std::string_view path) -> std::string override;

  void InvalidateCache(std::string_view path);
  void ClearCache();

private:
  // Forgets `norm` and everything under it.
  void ForgetTree(const std::string &norm);
  bool IsLocalPath(std::string_view path) const;
  auto UnderMount(std::string_view path) const -> std::optional<std::string>;
  std::string NormalizeRemotePath(std::string_view p) const;
};
