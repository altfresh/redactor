#include "DiskSync.hpp"
#include "Editor.hpp"
#include "Basics/Fnv64.hpp"
#include "TextEngine/DocDetect.hpp"
#include <chrono>
#include <filesystem>

auto DiskSyncDecide(const DiskRecord &recorded, const DiskNow &now, bool dirty) -> DiskAction
{
  if (!now.stamp) {
    return recorded.stamp ? DiskAction::DELETED : DiskAction::NONE;
  }
  if (recorded.stamp && *recorded.stamp == *now.stamp && !recorded.racy) {
    return DiskAction::NONE;
  }
  if (recorded.seen_stamp && *recorded.seen_stamp == *now.stamp && !recorded.seen_racy) {
    return DiskAction::NONE;
  }
  if (!now.hash) {
    return DiskAction::READ;
  }
  if (recorded.stamp && recorded.hash == *now.hash) {
    return DiskAction::RECORD;
  }
  if (recorded.seen_stamp && recorded.seen_hash == *now.hash) {
    return DiskAction::SEEN;
  }
  if (!dirty) {
    return DiskAction::RELOAD;
  }
  return now.matches_buffer ? DiskAction::ADOPT : DiskAction::CONFLICT;
}

auto DiskHash(std::string_view bytes) -> U64
{
  return Fnv64::HashStr(Fnv64::HashInit(), bytes);
}

auto DiskStampRacy(const FS::FileStamp &stamp, I64 now_ns) -> bool
{
  return now_ns - stamp.mtime < DISK_RACY_NS;
}

auto DiskClockNow() -> I64
{
  auto now = std::filesystem::file_time_type::clock::now();
  return (I64)std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
}

auto DiskStampOf(std::string_view path) -> std::optional<FS::FileStamp>
{
  if (!FS::IsBackendLocal()) return std::nullopt;
  return FS::Local::GetFileStamp(path);
}

void DiskRecordBytes(DiskRecord &record, std::optional<FS::FileStamp> stamp, std::string_view bytes)
{
  record = {
    .stamp = stamp,
    .hash = DiskHash(bytes),
    .racy = stamp && DiskStampRacy(*stamp, DiskClockNow()),
  };
}

void DiskRecordPath(DiskRecord &record, std::string_view path)
{
  std::optional<FS::FileStamp> stamp = DiskStampOf(path);
  std::optional<std::string> bytes = stamp ? FS::ReadRawFileString(path) : std::nullopt;
  DiskRecordBytes(record, bytes ? stamp : std::nullopt, bytes.value_or(""));
}

void DiskMarkSeen(DiskRecord &record, std::optional<FS::FileStamp> stamp, std::string_view bytes)
{
  record.seen_stamp = stamp;
  record.seen_hash = DiskHash(bytes);
  record.seen_racy = stamp && DiskStampRacy(*stamp, DiskClockNow());
}

// The file's bytes the buffer would save.
static
auto _DiskBufferBytes(Editor &editor) -> std::string
{
  return DocConvToStr(editor.buffer.GetRange(editor.buffer.GetWholeRange()), DocConvDir::WRITE, editor.doc_info);
}

auto DiskProbe(Editor &editor, const DiskRecord &record, bool dirty, DiskNow &now,
               std::optional<std::string> &bytes) -> DiskAction
{
  const std::string &path = editor.file_target.filename;
  now = DiskNow{};
  now.stamp = DiskStampOf(path);
  DiskAction action = DiskSyncDecide(record, now, dirty);
  if (action != DiskAction::READ) return action;
  bytes = FS::ReadRawFileString(path);
  if (!bytes) {
    now = {}; // gone since the stat
  } else {
    now.hash = DiskHash(*bytes);
    bool known = (record.stamp && record.hash == *now.hash) || (record.seen_stamp && record.seen_hash == *now.hash);
    if (dirty && !known) now.matches_buffer = _DiskBufferBytes(editor) == *bytes;
  }
  return DiskSyncDecide(record, now, dirty);
}

bool Editor::TracksDisk() const
{
  return this->file_target.is_file && !this->file_target.filename.empty() && !this->is_diff && !this->review &&
         !this->read_only && !this->IsImage() && !this->IsHex() && !this->is_sql_scratch && !this->IsSpecialTab() && FS::IsBackendLocal();
}

bool Editor::SaveWouldOverwrite()
{
  if (!this->TracksDisk()) return false;
  DiskNow now;
  std::optional<std::string> bytes;
  // As if there were unsaved changes: a save replaces whatever is there,
  // including a version already flagged.
  DiskRecord record = this->disk;
  record.seen_stamp = std::nullopt;
  DiskAction action = DiskProbe(*this, record, true, now, bytes);
  if (action == DiskAction::RECORD) DiskRecordBytes(this->disk, now.stamp, *bytes);
  return action == DiskAction::CONFLICT;
}

void Editor::KeepMine()
{
  DiskRecordPath(this->disk, this->file_target.filename);
  this->disk_notice = DiskNotice::NONE;
}
