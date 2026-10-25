#include "DiskSync.hpp"
#include "Basics/Fnv64.hpp"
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
