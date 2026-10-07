#include "Doctor.hpp"
#include <algorithm>
#include <chrono>
#include <deque>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <cstdarg>

using namespace Doctor;

struct Doctor_Impl
{
  mutable std::shared_mutex mutex;
  std::set<std::string> enabled_contexts;

  static constexpr UZ kMaxLogs = 200;
  std::deque<Log> logs;
  std::vector<ProfileStat> profile_stats;

  void EnableContext(std::string_view context_name)
  {
    std::unique_lock lock(mutex);
    enabled_contexts.insert(std::string(context_name));
  }

  bool IsContextEnabled(std::string_view context_name) const
  {
    if (context_name.empty()) {
      return true; // Default to true if no context is specified
    }

    std::shared_lock lock(mutex);
    return enabled_contexts.contains(std::string(context_name));
  }

  void PushLog(Log log)
  {
    std::unique_lock lock(mutex);
    logs.push_back(std::move(log));
    if (logs.size() > kMaxLogs) {
      logs.pop_front();
    }
  }

  void RecordProfile(const char *name, double duration_us)
  {
    std::unique_lock lock(mutex);
    auto it = std::find_if(profile_stats.begin(), profile_stats.end(),
                            [&](const ProfileStat &s){ return s.name == name; });
    if (it == profile_stats.end()) {
      profile_stats.push_back(ProfileStat{
        .name = name, .count = 0, .last_us = 0, .min_us = duration_us,
        .max_us = duration_us, .avg_us = 0,
      });
      it = profile_stats.end() - 1;
    }
    it->count += 1;
    it->last_us = duration_us;
    it->min_us = std::min(it->min_us, duration_us);
    it->max_us = std::max(it->max_us, duration_us);
    it->avg_us += (duration_us - it->avg_us) / static_cast<double>(it->count);
    it->last_timestamp = std::chrono::system_clock::now();
  }
};

static Doctor_Impl _DOCTOR;

void Doctor::Init()
{
  /* for now does nothing */
}

static void PrintLogV(std::string_view log_context, Logt logt, const char *fmt, va_list args, UZ line=0, const char *fn=nullptr)
{
  if (logt != Doctor::Logt::FATAL) {
    if ( !_DOCTOR.IsContextEnabled(log_context)) {
      return; // Skip logging if context is not enabled
    }
  }

  {
    va_list args_copy;
    va_copy(args_copy, args);
    char msg_buf[512];
    vsnprintf(msg_buf, sizeof(msg_buf), fmt, args_copy);
    va_end(args_copy);
    _DOCTOR.PushLog(Log{
      .typ = logt,
      .msg = std::string(msg_buf),
      .timestamp = std::chrono::system_clock::now(),
    });
  }

  const char *pfx = "";
  switch (logt) {
  case Logt::INFO:    pfx = "\x1b[34mInf"; break;
  case Logt::ERROR:   pfx = "\x1b[31mErr"; break;
  case Logt::FATAL:   pfx = "\x1b[31mRIP"; break;
  case Logt::WARNING: pfx = "\x1b[33mWrn"; break;
  }

  std::stringstream ss;
  ss << std::this_thread::get_id();
  if (!log_context.empty()) {
    ss << " <" << log_context << ">";
  } 
  std::string ss_str = ss.str();
  fprintf(stderr, "%s [%s] \x1b[37m", pfx, ss_str.c_str());
  vfprintf(stderr, fmt, args);
  if (fn != nullptr) {
    fprintf(stderr, " @ %s:%d", fn, (int)line);
  }
  fprintf(stderr, "\x1b[0m\n");
}

void Doctor::EnableContext(std::string_view context_name)
{
  _DOCTOR.EnableContext(context_name);
}

void Doctor::LogTrace(UZ line, const char *fn, const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV("", Logt::INFO, fmt, args, line, fn);
  va_end(args);
}

void Doctor::LogInfo(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV("", Logt::INFO, fmt, args);
  va_end(args);
}

void Doctor::LogError(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV("", Logt::ERROR, fmt, args);
  va_end(args);
}

void Doctor::LogWarning(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV("", Logt::WARNING, fmt, args);
  va_end(args);
}

void Doctor::Fatal(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV("", Logt::FATAL, fmt, args);
  va_end(args);
  exit(1);
}

void Doctor::IterLogs(std::function<void(const Log &log)> CallBack)
{
  std::shared_lock lock(_DOCTOR.mutex);
  for (const Log &log : _DOCTOR.logs) {
    CallBack(log);
  }
}

void Doctor::IterProfileStats(std::function<void(const ProfileStat &stat)> CallBack)
{
  std::shared_lock lock(_DOCTOR.mutex);
  for (const ProfileStat &stat : _DOCTOR.profile_stats) {
    CallBack(stat);
  }
}

void Doctor::Deinit()
{
  /* for now does nothing */
}

void Doctor::Profile(const char *name, std::function<void()> CallBack)
{
  auto start = std::chrono::high_resolution_clock::now();
  CallBack();
  auto end = std::chrono::high_resolution_clock::now();
  double us = std::chrono::duration<double, std::micro>(end - start).count();
  _DOCTOR.RecordProfile(name, us);
}

Doctor::ProfileScope::ProfileScope(const char *scope_name)
  : name(scope_name), start(std::chrono::high_resolution_clock::now())
{
}

Doctor::ProfileScope::~ProfileScope()
{
  auto end = std::chrono::high_resolution_clock::now();
  double us = std::chrono::duration<double, std::micro>(end - start).count();
  _DOCTOR.RecordProfile(name, us);
}

auto Doctor::At(std::string_view context) -> LogContext
{
  return {context};
}

void LogContext::Info(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV(group, Logt::INFO, fmt, args);
  va_end(args);
}

void LogContext::Error(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV(group, Logt::ERROR, fmt, args);
  va_end(args);
}

void LogContext::Warning(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV(group, Logt::WARNING, fmt, args);
  va_end(args);
}

void LogContext::Fatal(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV(group, Logt::FATAL, fmt, args);
  va_end(args);
  exit(1);
}
