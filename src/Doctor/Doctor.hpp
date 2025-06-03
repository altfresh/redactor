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
  str msg;
};

void Init();
void Deinit();

void LogInfo(const char *fmt, ...);
void LogError(const char *msg, ...);
void LogWarning(const char *msg, ...);
[[noreturn]]
void Fatal(const char *msg, ...);

void Profile(const char *name, std::function<void()> CallBack);

void IterLogs(std::function<void(const Log &log)> CallBack);

};

#endif
