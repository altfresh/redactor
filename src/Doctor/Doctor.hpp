#pragma once
#include "Basics/Defines.hpp"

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

void Profile(const char *name, Closure<void()> callback);

void IterLogs(Closure<void(const Log &log)> callback);

};
