#include "Redactor/RemoteVfs.hpp"
#include <algorithm>
#include <filesystem>

// The served folder is reached by relative paths (listings give relative
// paths, and the server refuses absolute ones outside its folder), so an
// absolute path is this machine's: the local project stays readable while
// connected (#433). The one exception is the mount point, if there is one:
// what is under it is the served folder's too.
bool RemoteVfs::IsLocalPath(std::string_view path) const
{
  if (!std::filesystem::path(path).is_absolute()) return false;
  return !UnderMount(path).has_value();
}

auto RemoteVfs::UnderMount(std::string_view path) const -> std::optional<std::string>
{
  return RemotePathUnderMount(mount, path);
}

void RemoteVfs::SetMount(std::string_view dir)
{
  std::string m = std::filesystem::path(dir).lexically_normal().generic_string();
  while (m.size() > 1 && m.back() == '/') m.pop_back();
  std::lock_guard<std::mutex> lock(mtx);
  this->mount = std::move(m);
  if (client) client->mount = this->mount;
  cache.clear();
}

RemoteVfs::RemoteVfs(RemoteClient *c) : client(c)
{
}

RemoteVfs::~RemoteVfs()
{
}

void RemoteVfs::SetClient(RemoteClient *c)
{
  std::lock_guard<std::mutex> lock(mtx);
  this->client = c;
  cache.clear();
}

std::string RemoteVfs::NormalizeRemotePath(std::string_view p) const
{
  if (p.empty() || p == ".") return ".";
  if (auto under = UnderMount(p)) return *under;

  std::string s(p);
  std::replace(s.begin(), s.end(), '\\', '/');

  while (s.starts_with("./")) {
    s = s.substr(2);
  }

  while (s.size() > 1 && s.ends_with('/')) {
    s.pop_back();
  }

  return s.empty() ? "." : s;
}

bool RemoteVfs::IsDir(std::string_view path)
{
  if (IsLocalPath(path)) return FS::Local::IsDir(path);
  if (!client) return false;
  std::string norm = NormalizeRemotePath(path);
  if (norm == ".") return true;

  auto stat = client->FsStat(norm);
  return stat.has_value() && stat->is_dir;
}

auto RemoteVfs::ListDir(std::string_view path) -> std::vector<FS::Entry>
{
  if (IsLocalPath(path)) return FS::Local::ListDir(path);
  if (!client) return {};
  std::string norm = NormalizeRemotePath(path);
  auto entries = client->FsListDir(norm);
  if (!entries) return {};

  // Ensure entries retain path relative to directory if not already
  std::vector<FS::Entry> result;
  for (auto &e : *entries) {
    std::string full_path = (norm == ".") ? e.path : (norm + "/" + e.path);
    result.push_back(FS::Entry{
      .path = full_path,
      .is_dir = e.is_dir,
      .is_symlink = e.is_symlink
    });
  }
  return result;
}

auto RemoteVfs::ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>>
{
  if (IsLocalPath(path)) return FS::Local::ReadRawFile(path);
  if (!client) return std::nullopt;
  std::string norm = NormalizeRemotePath(path);

  {
    std::lock_guard<std::mutex> lock(mtx);
    auto it = cache.find(norm);
    if (it != cache.end()) {
      return it->second;
    }
  }

  auto bytes = client->FsReadFile(norm);
  if (bytes) {
    std::lock_guard<std::mutex> lock(mtx);
    cache[norm] = *bytes;
  }
  return bytes;
}

auto RemoteVfs::ReadRawFileString(std::string_view path) -> std::optional<std::string>
{
  auto bytes = ReadRawFile(path);
  if (!bytes) return std::nullopt;
  return std::string(bytes->begin(), bytes->end());
}

// Pieces aren't cached: a file read whole is, and is cut from.
auto RemoteVfs::ReadFileRange(std::string_view path, U64 offset, U64 length) -> std::optional<std::vector<U8>>
{
  if (IsLocalPath(path)) return FS::Local::ReadFileRange(path, offset, length);
  if (!client) return std::nullopt;
  std::string norm = NormalizeRemotePath(path);

  {
    std::lock_guard<std::mutex> lock(mtx);
    auto it = cache.find(norm);
    if (it != cache.end()) {
      const std::vector<U8> &bytes = it->second;
      if (offset >= bytes.size()) return std::vector<U8>();
      U64 end = offset + std::min<U64>(length, bytes.size() - offset);
      return std::vector<U8>(bytes.begin() + offset, bytes.begin() + end);
    }
  }

  auto range = client->FsReadFileRange(norm, offset, length);
  if (!range) return std::nullopt;
  return std::move(range->bytes);
}

auto RemoteVfs::GetFileSize(std::string_view path) -> std::optional<U64>
{
  if (IsLocalPath(path)) return FS::Local::GetFileSize(path);
  if (!client) return std::nullopt;
  std::string norm = NormalizeRemotePath(path);

  {
    std::lock_guard<std::mutex> lock(mtx);
    auto it = cache.find(norm);
    if (it != cache.end()) return (U64)it->second.size();
  }

  auto range = client->FsReadFileRange(norm, 0, 0);
  if (!range) return std::nullopt;
  return range->size;
}

bool RemoteVfs::WriteRawFile(std::string_view path, std::span<const U8> data)
{
  if (IsLocalPath(path)) return FS::Local::WriteRawFile(path, data);
  if (!client) return false;
  std::string norm = NormalizeRemotePath(path);

  bool ok = client->FsWriteFile(norm, data);
  if (ok) {
    std::lock_guard<std::mutex> lock(mtx);
    cache[norm] = std::vector<U8>(data.begin(), data.end());
  }
  return ok;
}

auto RemoteVfs::GetFileModTime(std::string_view path) -> std::optional<std::filesystem::file_time_type>
{
  if (IsLocalPath(path)) return FS::Local::GetFileModTime(path);
  if (!client) return std::nullopt;
  std::string norm = NormalizeRemotePath(path);
  auto stat = client->FsStat(norm);
  if (stat) {
    return std::filesystem::file_time_type::clock::now();
  }
  return std::nullopt;
}

bool RemoteVfs::SamePath(std::string_view a, std::string_view b)
{
  if (IsLocalPath(a) || IsLocalPath(b)) {
    return IsLocalPath(a) && IsLocalPath(b) && FS::Local::SamePath(a, b);
  }
  return NormalizeRemotePath(a) == NormalizeRemotePath(b);
}

bool RemoteVfs::Exists(std::string_view path)
{
  if (IsLocalPath(path)) return FS::Local::Exists(path);
  if (!client) return false;
  std::string norm = NormalizeRemotePath(path);
  return norm == "." || client->FsExists(norm);
}

static const char *const kNoServer = "Not connected to the server";
static const char *const kAcrossMachines = "Can't do that between this machine and the server";

auto RemoteVfs::CreateDir(std::string_view path) -> std::string
{
  if (IsLocalPath(path)) return FS::Local::CreateDir(path);
  if (!client) return kNoServer;
  return client->FsCreateDir(NormalizeRemotePath(path));
}

auto RemoteVfs::Rename(std::string_view from, std::string_view to) -> std::string
{
  if (IsLocalPath(from) != IsLocalPath(to)) return kAcrossMachines;
  if (IsLocalPath(from)) return FS::Local::Rename(from, to);
  if (!client) return kNoServer;
  std::string norm_from = NormalizeRemotePath(from), norm_to = NormalizeRemotePath(to);
  std::string error = client->FsRename(norm_from, norm_to);
  // Even after an error: it may have happened without the answer arriving.
  ForgetTree(norm_from);
  ForgetTree(norm_to);
  return error;
}

auto RemoteVfs::Copy(std::string_view from, std::string_view to) -> std::string
{
  if (IsLocalPath(from) != IsLocalPath(to)) return kAcrossMachines;
  if (IsLocalPath(from)) return FS::Local::Copy(from, to);
  if (!client) return kNoServer;
  std::string norm_to = NormalizeRemotePath(to);
  std::string error = client->FsCopy(NormalizeRemotePath(from), norm_to);
  ForgetTree(norm_to);
  return error;
}

auto RemoteVfs::Remove(std::string_view path) -> std::string
{
  if (IsLocalPath(path)) return FS::Local::Remove(path);
  if (!client) return kNoServer;
  std::string norm = NormalizeRemotePath(path);
  std::string error = client->FsRemove(norm);
  ForgetTree(norm);
  return error;
}

void RemoteVfs::ForgetTree(const std::string &norm)
{
  std::lock_guard<std::mutex> lock(mtx);
  std::erase_if(cache, [&](const auto &item) {
    return item.first == norm || item.first.starts_with(norm + "/");
  });
}

void RemoteVfs::InvalidateCache(std::string_view path)
{
  std::string norm = NormalizeRemotePath(path);
  std::lock_guard<std::mutex> lock(mtx);
  cache.erase(norm);
}

void RemoteVfs::ClearCache()
{
  std::lock_guard<std::mutex> lock(mtx);
  cache.clear();
}
