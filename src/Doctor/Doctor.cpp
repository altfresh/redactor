#include "Doctor.hpp"
#include <chrono>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <thread>
#include <cstdarg>

using namespace Doctor;

struct Doctor_Impl
{
  mutable std::shared_mutex mutex;
  std::set<std::string> enabled_contexts;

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
  /* this function doesn't do anything right now as I'm not storing logs */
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
  auto duration = std::chrono::duration_cast<std::chrono::microseconds>(end - start);
  LogInfo("Profile: %s took %lld microseconds", name, duration.count());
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
