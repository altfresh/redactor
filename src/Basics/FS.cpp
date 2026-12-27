#include "FS.hpp"
#include "Basics/Owned.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>

#ifdef _WIN32
#include <io.h>
#include <process.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace FS
{

static int CurrentProcessId()
{
#ifdef _WIN32
  return _getpid();
#else
  return (int)getpid();
#endif
}

static bool SyncFile(FILE *f)
{
#ifdef _WIN32
  return _commit(_fileno(f)) == 0;
#else
  return fsync(fileno(f)) == 0;
#endif
}

static auto CopyLocal(std::string_view from, std::string_view to, std::filesystem::copy_options links) -> std::string
{
  namespace fs = std::filesystem;
  if (!Local::Exists(from)) return GetFileName(from) + " no longer exists";
  if (Local::Exists(to)) return GetFileName(to) + " already exists";
  // Copying a folder into itself would never end.
  fs::path rel = fs::path(to).lexically_normal().lexically_relative(fs::path(from).lexically_normal());
  if (!rel.empty() && *rel.begin() != "..") return "Can't copy a folder into itself";
  std::error_code ec;
  fs::copy(from, to, fs::copy_options::recursive | links, ec);
  return ec ? ec.message() : "";
}

// Atomic: the content goes to a temporary file beside the target, is
// flushed and synced, and only then renamed over it. Any failure removes the
// temporary file and leaves the target as it was. owner_only creates the file
// readable and writable by its owner alone (0600) from the start, for files
// that hold a secret; otherwise the existing file's permissions are kept.
static bool AtomicWrite(std::string_view path, std::span<const U8> span, bool owner_only)
{
  namespace fs = std::filesystem;
  static std::atomic<unsigned> s_counter{0};
  std::error_code ec;
  // Write through a symlink, not over it.
  fs::path target = fs::weakly_canonical(fs::path(std::string(path)), ec);
  if (ec) target = fs::path(std::string(path));
  if (target.filename().empty()) return false;

  fs::path tmp = target.parent_path() / ("." + target.filename().string() + ".tmp" +
                                          std::to_string(CurrentProcessId()) + "-" +
                                          std::to_string(s_counter.fetch_add(1)));
  FILE *f = nullptr;
#ifndef _WIN32
  if (owner_only) {
    // Not fopen then chmod: another user could open the file in between.
    int fd = ::open(tmp.string().c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0) {
      f = fdopen(fd, "wb");
      if (!f) ::close(fd);
    }
  } else
#endif
  {
    f = fopen(tmp.string().c_str(), "wb");
  }
  if (!f) return false;

  bool ok = span.empty() || fwrite(span.data(), 1, span.size(), f) == span.size();
  ok = ok && fflush(f) == 0;
  ok = ok && SyncFile(f);
  ok = (fclose(f) == 0) && ok;
  if (ok) {
    // Keep the existing file's permissions where possible.
    std::error_code perm_ec;
    fs::file_status st = fs::status(target, perm_ec);
    if (!owner_only && !perm_ec && fs::is_regular_file(st)) fs::permissions(tmp, st.permissions(), perm_ec);
    fs::rename(tmp, target, ec);
    ok = !ec;
  }
  if (!ok) fs::remove(tmp, ec);
  return ok;
}

struct LocalVFS : public IVFS
{
  bool IsDir(std::string_view path) override
  {
    std::error_code ec;
    return std::filesystem::is_directory(path, ec);
  }

  auto ListDir(std::string_view path) -> std::vector<Entry> override
  {
    std::vector<Entry> entries;
    std::error_code ec;

    for (const auto &entry : std::filesystem::directory_iterator(path, ec)) {
      if (ec) break;
      std::error_code entry_ec;
      bool is_sym = entry.is_symlink(entry_ec);
      std::error_code dir_ec;
      bool is_dir = entry.is_directory(dir_ec);

      entries.push_back(Entry{
        .path = entry.path().string(),
        .is_dir = is_dir,
        .is_symlink = is_sym
      });
    }

    return entries;
  }

  auto ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>> override
  {
    std::string _path{path};
    std::vector<U8> result;
    Owned<FILE *, [](FILE *f) { fclose(f); }> file(fopen(_path.c_str(), "rb"));
    if (!file) {
      return std::nullopt;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
      return std::nullopt;
    }
    long file_size = ftell(file);
    if (file_size < 0) {
      return std::nullopt;
    }
    result.resize((size_t)file_size);
    fseek(file, 0, SEEK_SET);

    size_t read = fread(result.data(), 1, result.size(), file);
    result.resize(read);

    return result;
  }

  auto ReadRawFileString(std::string_view path) -> std::optional<std::string> override
  {
    std::string _path{path};
    std::string result;
    Owned<FILE *, [](FILE *f) { fclose(f); }> file(fopen(_path.c_str(), "rb"));
    if (!file) {
      return std::nullopt;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
      return std::nullopt;
    }
    long file_size = ftell(file);
    if (file_size < 0) {
      return std::nullopt;
    }
    result.resize((size_t)file_size);
    fseek(file, 0, SEEK_SET);

    size_t read = fread(result.data(), 1, result.size(), file);
    result.resize(read);

    return result;
  }

  auto ReadFileRange(std::string_view path, U64 offset, U64 length) -> std::optional<std::vector<U8>> override
  {
    std::string _path{path};
    Owned<FILE *, [](FILE *f) { fclose(f); }> file(fopen(_path.c_str(), "rb"));
    if (!file) {
      return std::nullopt;
    }
    std::optional<U64> size = this->GetFileSize(path);
    if (!size) {
      return std::nullopt;
    }
    std::vector<U8> result;
    if (offset >= *size) {
      return result;
    }
#ifdef _WIN32
    if (_fseeki64(file, (long long)offset, SEEK_SET) != 0) {
#else
    if (fseeko(file, (off_t)offset, SEEK_SET) != 0) {
#endif
      return std::nullopt;
    }
    result.resize((size_t)std::min(length, *size - offset));
    size_t read = fread(result.data(), 1, result.size(), file);
    result.resize(read);
    return result;
  }

  auto GetFileSize(std::string_view path) -> std::optional<U64> override
  {
    std::error_code ec;
    auto size = std::filesystem::file_size(path, ec);
    if (ec) {
      return std::nullopt;
    }
    return (U64)size;
  }

  bool WriteRawFile(std::string_view path, std::span<const U8> span) override
  {
    return AtomicWrite(path, span, false);
  }

  auto GetFileModTime(std::string_view path) -> std::optional<std::filesystem::file_time_type> override
  {
    std::error_code ec;
    auto time = std::filesystem::last_write_time(path, ec);
    if (ec) {
      return std::nullopt;
    }
    return time;
  }

  bool SamePath(std::string_view a, std::string_view b) override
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

  bool Exists(std::string_view path) override
  {
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::symlink_status(path, ec));
  }

  auto CreateDir(std::string_view path) -> std::string override
  {
    std::error_code ec;
    if (std::filesystem::create_directory(path, ec)) return "";
    return ec ? ec.message() : GetFileName(path) + " already exists";
  }

  auto Rename(std::string_view from, std::string_view to) -> std::string override
  {
    if (this->Exists(to)) return GetFileName(to) + " already exists";
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return ec ? ec.message() : "";
  }

  auto Copy(std::string_view from, std::string_view to) -> std::string override
  {
    return CopyLocal(from, to, std::filesystem::copy_options::none);
  }

  auto Remove(std::string_view path) -> std::string override
  {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    return ec ? ec.message() : "";
  }
};

static LocalVFS s_local_vfs;
// Set on the main thread, read from any (job-pool tasks read files through
// it). As with GitService's remote client, whoever frees a backend stops the
// threads that may be using it first.
static std::atomic<IVFS *> s_backend{&s_local_vfs};

void SetBackend(IVFS *backend)
{
  s_backend.store(backend ? backend : &s_local_vfs, std::memory_order_release);
}

IVFS *GetBackend()
{
  return s_backend.load(std::memory_order_acquire);
}

void ResetBackend()
{
  s_backend.store(&s_local_vfs, std::memory_order_release);
}

bool IsBackendLocal()
{
  return GetBackend() == &s_local_vfs;
}

namespace Local
{
  auto GetFileStamp(std::string_view path) -> std::optional<FileStamp>
  {
    std::error_code ec;
    std::filesystem::path p(path);
    auto time = std::filesystem::last_write_time(p, ec);
    if (ec) return std::nullopt;
    auto size = std::filesystem::file_size(p, ec);
    if (ec) return std::nullopt;
    return FileStamp{
      .mtime = (I64)std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count(),
      .size = (U64)size,
    };
  }

  bool IsDir(std::string_view path) { return s_local_vfs.IsDir(path); }
  auto ListDir(std::string_view path) -> std::vector<Entry> { return s_local_vfs.ListDir(path); }
  auto ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>> { return s_local_vfs.ReadRawFile(path); }
  auto ReadRawFileString(std::string_view path) -> std::optional<std::string> { return s_local_vfs.ReadRawFileString(path); }
  auto ReadFileRange(std::string_view path, U64 offset, U64 length) -> std::optional<std::vector<U8>> { return s_local_vfs.ReadFileRange(path, offset, length); }
  auto GetFileSize(std::string_view path) -> std::optional<U64> { return s_local_vfs.GetFileSize(path); }
  bool WriteRawFile(std::string_view path, std::span<const U8> data) { return s_local_vfs.WriteRawFile(path, data); }
  bool WritePrivateFile(std::string_view path, std::span<const U8> data) { return AtomicWrite(path, data, true); }
  bool CreatePrivateDir(std::string_view path)
  {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(std::string(path)), ec);
    if (ec) return false;
#ifndef _WIN32
    std::filesystem::permissions(std::filesystem::path(std::string(path)), std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace, ec);
    if (ec) return false;
#endif
    return true;
  }
  auto GetFileModTime(std::string_view path) -> std::optional<std::filesystem::file_time_type> { return s_local_vfs.GetFileModTime(path); }
  bool SamePath(std::string_view a, std::string_view b) { return s_local_vfs.SamePath(a, b); }
  bool Exists(std::string_view path) { return s_local_vfs.Exists(path); }
  auto CreateDir(std::string_view path) -> std::string { return s_local_vfs.CreateDir(path); }
  auto Rename(std::string_view from, std::string_view to) -> std::string { return s_local_vfs.Rename(from, to); }
  auto Copy(std::string_view from, std::string_view to) -> std::string { return s_local_vfs.Copy(from, to); }
  auto CopyKeepingLinks(std::string_view from, std::string_view to) -> std::string { return CopyLocal(from, to, std::filesystem::copy_options::copy_symlinks); }
  auto Remove(std::string_view path) -> std::string { return s_local_vfs.Remove(path); }
}

auto ResolveVirtualPath(std::filesystem::path path) -> std::string
{
  std::error_code ec;
  auto resolved = std::filesystem::canonical(path, ec);
  if (!ec) return resolved.string();
  auto weakly = std::filesystem::weakly_canonical(path, ec);
  if (!ec) return weakly.string();
  auto absolute = std::filesystem::absolute(path, ec);
  return ec ? path.lexically_normal().string() : absolute.lexically_normal().string();
}

bool SamePath(std::string_view a, std::string_view b)
{
  return GetBackend()->SamePath(a, b);
}

bool IsDir(std::string_view path)
{
  return GetBackend()->IsDir(path);
}

auto ListDir(std::string_view path) -> std::vector<Entry>
{
  return GetBackend()->ListDir(path);
}

auto ReadRawFile(std::string_view path) -> std::optional<std::vector<U8>>
{
  return GetBackend()->ReadRawFile(path);
}

auto ReadRawFileString(std::string_view path) -> std::optional<std::string>
{
  return GetBackend()->ReadRawFileString(path);
}

auto ReadFileRange(std::string_view path, U64 offset, U64 length) -> std::optional<std::vector<U8>>
{
  return GetBackend()->ReadFileRange(path, offset, length);
}

auto GetFileSize(std::string_view path) -> std::optional<U64>
{
  return GetBackend()->GetFileSize(path);
}

bool WriteRawFile(std::string_view path, std::span<const U8> span)
{
  return GetBackend()->WriteRawFile(path, span);
}

bool Exists(std::string_view path)
{
  return GetBackend()->Exists(path);
}

auto CreateDir(std::string_view path) -> std::string
{
  return GetBackend()->CreateDir(path);
}

auto Rename(std::string_view from, std::string_view to) -> std::string
{
  return GetBackend()->Rename(from, to);
}

auto Copy(std::string_view from, std::string_view to) -> std::string
{
  return GetBackend()->Copy(from, to);
}

auto Remove(std::string_view path) -> std::string
{
  return GetBackend()->Remove(path);
}

auto GetFileName(std::string_view path) -> std::string
{
  std::filesystem::path p(path);
  return p.filename().string();
}

auto GetFileModTime(std::string_view path) -> std::optional<std::filesystem::file_time_type>
{
  return GetBackend()->GetFileModTime(path);
}

}
