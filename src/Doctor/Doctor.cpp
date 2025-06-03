#include "Doctor.hpp"
#include "Basics/StrBuf.hpp"
#include <chrono>
#include <sstream>
#include <string>
#include <thread>
#include "Basics/Vec.hpp"
#include "SDL3/SDL_mutex.h"

using namespace Doctor;

void Doctor::Init()
{
  /* for now does nothing */
}

/* Don't use __DOCTOR_INTERN past this */

static void PrintLogV(Logt logt, const char *fmt, va_list args)
{
  const char *pfx = "";
  switch (logt) {
  case Logt::INFO: pfx = "\x1b[34mInf"; break;
  case Logt::ERROR: pfx = "\x1b[31mErr"; break;
  case Logt::WARNING: pfx = "\x1b[33mWrn"; break;
  }

  std::stringstream ss;
  ss << std::this_thread::get_id();
  std::string ss_str = ss.str();
  fprintf(stderr, "%s [%s] \x1b[37m", pfx, ss_str.c_str());
  vfprintf(stderr, fmt, args);
  fprintf(stderr, "\x1b[0m\n");
}

void Doctor::LogInfo(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV(Logt::INFO, fmt, args);
  va_end(args);
}

void Doctor::LogError(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV(Logt::ERROR, fmt, args);
  va_end(args);
}

void Doctor::LogWarning(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV(Logt::WARNING, fmt, args);
  va_end(args);
}

void Doctor::Fatal(const char *fmt, ...)
{
  va_list args;
  va_start(args, fmt);
  PrintLogV(Logt::ERROR, fmt, args);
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

