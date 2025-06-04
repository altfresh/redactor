#ifndef REDACTOR_DOCTOR_HPP
#define REDACTOR_DOCTOR_HPP

#include "Basics/Defines.hpp"
#include <functional>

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
  Str msg;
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

#endif
