#pragma once
// File access confined to a workspace folder, for what a remote client asks
// of `redactor --serve`. A path check followed by an open by name leaves a
// window: between the two, a symlink inside the workspace can be swapped for
// one that leads out, and the open follows it. Here the kernel resolves every
// path below an open handle on the root and refuses to leave it, so there is
// nothing to swap:
// - Linux 5.6+: openat2 with RESOLVE_BENEATH (no `..` above the root) and
//   RESOLVE_NO_MAGICLINKS (no /proc/<pid>/fd tricks).
// - Where openat2 is missing (older kernels, macOS), and for absolute
//   symlinks, which openat2 refuses even when they stay inside: a walk one
//   component at a time with O_NOFOLLOW, reading each link and following it
//   only where it stays inside.
// - Windows: the lexical check and a canonical-path check, as before.
// Either way, symlinks that stay inside the workspace work.
//
// `root` is the workspace folder; `path` is what the client sent, relative to
// it or absolute inside it.

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Basics/FS.hpp"
#include "Basics/Types.hpp"

namespace WorkspaceFs
{

// `path` relative to `root` with `.` and `..` worked out by name, or nothing
// if it leads out of it (or holds a NUL). "." is the root itself. Nothing on
// disk is looked at: a symlink is only refused when a file is opened.
auto Relative(std::string_view root, std::string_view path) -> std::optional<std::string>;

auto ReadFile(std::string_view root, std::string_view path) -> std::optional<std::vector<U8>>;
// [offset, offset + length) of the file, cut at its end.
auto ReadRange(std::string_view root, std::string_view path, U64 offset, U64 length) -> std::optional<std::vector<U8>>;
auto FileSize(std::string_view root, std::string_view path) -> std::optional<U64>;

// Replaces the file whole (a temporary file, then a rename in the same
// folder), keeping its permissions. The folder must exist. A symlink at the
// name that stays inside is written through, in place.
bool WriteFile(std::string_view root, std::string_view path, std::span<const U8> data);

struct Stat
{
  bool exists = false;
  bool is_dir = false;
  bool is_symlink = false;  // the name itself is a link
  std::optional<I64> mtime_ms;
};
// Nothing if the path leads out; exists=false if there's nothing there (or it
// can't be reached without leaving).
auto StatPath(std::string_view root, std::string_view path) -> std::optional<Stat>;

// The folder's entries, with paths relative to `root`; nothing if it isn't a
// folder that can be reached.
auto ListDir(std::string_view root, std::string_view path) -> std::optional<std::vector<FS::Entry>>;

// Changing the tree. Each acts on the entry itself, never through a link at
// its name: a link is created, renamed, copied and removed as a link. None
// acts on the workspace folder itself. "" on success, else what went wrong.
// EntryExists: whether there is an entry, a link that leads nowhere or out
// included; nothing if the path leads out.
auto EntryExists(std::string_view root, std::string_view path) -> std::optional<bool>;
auto CreateDir(std::string_view root, std::string_view path) -> std::string;
// Refuses to replace an entry already at `to`.
auto Rename(std::string_view root, std::string_view from, std::string_view to) -> std::string;
// A folder with all it holds; links copied as links, never followed (one
// could lead outside). FIFOs, sockets and devices are left out.
auto CopyKeepingLinks(std::string_view root, std::string_view from, std::string_view to) -> std::string;
// A folder with all it holds.
auto Remove(std::string_view root, std::string_view path) -> std::string;

// Which way paths are resolved here: "openat2", "walk" or "path".
auto Method() -> const char *;

// Tests only: resolve as on a kernel without openat2 (true), or find out
// again (false).
void UseWalkForTesting(bool walk);

}
