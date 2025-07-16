#pragma once
#include <functional>
#include <string_view>

namespace Doctor
{

enum class Logt
{
  INFO,
  ERROR,
  WARNING
};

struct Log
{
  Logt typ;
  std::string_view msg;
};

void Init();
void Deinit();

void LogInfo(const char *fmt, ...);
void LogError(const char *msg, ...);
void LogWarning(const char *msg, ...);
[[noreturn]]
void Fatal(const char *msg, ...);

void Profile(const char *name, std::function<void()> callback);

void IterLogs(std::function<void(const Log &log)> callback);

};
