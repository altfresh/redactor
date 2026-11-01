#pragma once

#include "Basics/FS.hpp"
#include "Services/RemoteClient.hpp"
#include <string>
#include <unordered_map>
#include <mutex>

// Remote Virtual File System implementation of FS::IVFS.
// Translates all filesystem queries and modifications into RemoteClient
// RPC calls (fs.listDir, fs.readFile, fs.writeFile, fs.stat).
struct RemoteVfs : public FS::IVFS
{
  RemoteClient *client = nullptr;
  mutable std::mutex mtx;
  std::unordered_map<std::string, std::vector<U8>> cache;

  RemoteVfs(RemoteClient *c = nullptr);
  ~RemoteVfs() override;

  void SetClient(RemoteClient *c);

  bool IsDir(std::string_view path) override;
  auto ListDir(std::string_view path) -> std::vector<FS::Entry> override;
  auto ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>> override;
  auto ReadRawFileString(std::string_view path) -> std::optional<std::string> override;
  auto ReadFileRange(std::string_view path, U64 offset, U64 length) -> std::optional<std::vector<U8>> override;
  auto GetFileSize(std::string_view path) -> std::optional<U64> override;
  bool WriteRawFile(std::string_view path, std::span<const U8> data) override;
  auto GetFileModTime(std::string_view path) -> std::optional<std::filesystem::file_time_type> override;
  bool SamePath(std::string_view a, std::string_view b) override;

  void InvalidateCache(std::string_view path);
  void ClearCache();

private:
  static std::string NormalizeRemotePath(std::string_view p);
};
