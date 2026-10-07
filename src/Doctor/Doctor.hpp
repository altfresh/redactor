#pragma once
#include "Basics/Types.hpp"
#include <functional>
#include <string>
#include <string_view>
#include <chrono>

#define trace_log(...) Doctor::LogTrace(__LINE__, __FILE__, __VA_ARGS__)

namespace Doctor
{

enum class Logt
{
  INFO,
  ERROR,
  WARNING,
  FATAL
};

struct Log
{
  Logt typ;
  std::string msg;
  std::chrono::system_clock::time_point timestamp;
};

// Aggregated stats for one named profiling site (e.g. "Frame",
// "TreeSitter::Edit"). Aggregated rather than raw per-call samples, since
// high-frequency sites would otherwise flood a bounded buffer in seconds.
struct ProfileStat
{
  std::string name;
  UZ count = 0;
  double last_us = 0.0;
  double min_us = 0.0;
  double max_us = 0.0;
  double avg_us = 0.0;
  std::chrono::system_clock::time_point last_timestamp = {};
};

struct LogContext
{
  std::string_view group;

  [[gnu::format(printf, 2, 3)]]
  void Info(const char *fmt, ...);
  [[gnu::format(printf, 2, 3)]]
  void Error(const char *fmt, ...);
  [[gnu::format(printf, 2, 3)]]
  void Warning(const char *fmt, ...);
  [[noreturn, gnu::format(printf, 2, 3)]]
  void Fatal(const char *fmt, ...);
};

void EnableContext(std::string_view context_name);

void Init();
void Deinit();

void LogTrace(UZ line, const char *fn, const char *fmt, ...);
void LogInfo(const char *fmt, ...);
void LogError(const char *fmt, ...);
void LogWarning(const char *fmt, ...);
[[noreturn]]
void Fatal(const char *fmt, ...);

auto At(std::string_view group) -> LogContext;

void Profile(const char *name, std::function<void()> callback);

// RAII alternative to Profile() for blocks that are awkward to wrap in a
// lambda (e.g. functions with multiple/early returns). Same scope-exit idiom
// as Basics/Defer.hpp, specialized to record a named timing sample.
struct ProfileScope
{
  const char *name;
  std::chrono::high_resolution_clock::time_point start;

  explicit ProfileScope(const char *name);
  ~ProfileScope();

  ProfileScope(const ProfileScope&) = delete;
  ProfileScope& operator=(const ProfileScope&) = delete;
};

void IterLogs(std::function<void(const Log &log)> callback);
void IterProfileStats(std::function<void(const ProfileStat &stat)> callback);

};
