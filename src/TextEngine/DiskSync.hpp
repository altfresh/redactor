/* keeping an open buffer in step with its file when something else writes it */
#pragma once

#include "Basics/FS.hpp"
#include "Basics/Types.hpp"
#include <optional>
#include <string_view>

// What a buffer last matched on disk: the file's stamp then, and a hash of its
// bytes (a touch changes the stamp, not the bytes).
struct DiskRecord
{
  std::optional<FS::FileStamp> stamp = std::nullopt; // nullopt: there was no file
  U64 hash = 0;
  // The stamp was taken so soon after the file's mtime that another write in
  // the same clock tick, of the same size, would leave it unchanged: until a
  // look at the bytes, an equal stamp proves nothing.
  bool racy = false;
  // The version last flagged and left alone (a conflict, or a text that
  // wouldn't load), so a check doesn't read it again every time; racy as above.
  std::optional<FS::FileStamp> seen_stamp = std::nullopt;
  U64 seen_hash = 0;
  bool seen_racy = false;
};

// The file as it is now: always its stamp; its bytes' hash once read.
struct DiskNow
{
  std::optional<FS::FileStamp> stamp = std::nullopt;
  std::optional<U64> hash = std::nullopt;
  bool matches_buffer = false; // the bytes, read, are the buffer's text
};

enum class DiskAction
{
  NONE,     // nothing changed
  READ,     // maybe changed: read the bytes (DiskNow::hash) and decide again
  RECORD,   // same bytes as recorded (touched, or rewritten as they were): take the new stamp
  RELOAD,   // the buffer has no unsaved changes: take the disk's text
  ADOPT,    // unsaved changes, but the disk now holds exactly them: take the stamp, mark saved
  CONFLICT, // unsaved changes, and the disk holds a different text
  SEEN,     // the version already flagged, rewritten or racy: take its new stamp, nothing else
  DELETED,  // the file was there and isn't now
};

// A stamp this close to the time it was taken is racy (DiskRecord::racy).
static constexpr I64 DISK_RACY_NS = 2'000'000'000;

auto DiskSyncDecide(const DiskRecord &recorded, const DiskNow &now, bool dirty) -> DiskAction;
auto DiskHash(std::string_view bytes) -> U64;
// Whether `stamp`, read at `now_ns` (file clock nanoseconds), is racy.
auto DiskStampRacy(const FS::FileStamp &stamp, I64 now_ns) -> bool;
// The file clock now, in the units of FileStamp::mtime.
auto DiskClockNow() -> I64;

struct Editor;

// The file's stamp; nullopt for a remote backend, whose files aren't stamped.
auto DiskStampOf(std::string_view path) -> std::optional<FS::FileStamp>;
// Records `bytes` (stamped `stamp`) as what the buffer matches on disk.
void DiskRecordBytes(DiskRecord &record, std::optional<FS::FileStamp> stamp, std::string_view bytes);
// Records the file at `path` as it is now (no file: nothing recorded).
void DiskRecordPath(DiskRecord &record, std::string_view path);
// Records `bytes` as a version flagged and left alone (DiskRecord::seen_stamp).
void DiskMarkSeen(DiskRecord &record, std::optional<FS::FileStamp> stamp, std::string_view bytes);
// What the file is now, as DiskSyncDecide sees it against `record` for the
// editor's buffer, which is `dirty`: the stamp, and the bytes (in `bytes`)
// if that isn't enough.
auto DiskProbe(Editor &editor, const DiskRecord &record, bool dirty, DiskNow &now,
               std::optional<std::string> &bytes) -> DiskAction;
