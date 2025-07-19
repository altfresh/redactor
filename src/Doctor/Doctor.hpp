#pragma once
#include "Basics/Types.hpp"
#include <functional>
#include <string_view>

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
  std::string_view msg;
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

void IterLogs(std::function<void(const Log &log)> callback);

};
