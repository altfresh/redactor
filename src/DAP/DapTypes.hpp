#pragma once

#include <string>
#include <vector>

enum class DapSessionState {
  IDLE,
  INITIALIZING,
  RUNNING,
  PAUSED,
  STOPPED
};

struct DapBreakpoint {
  int id = 0;
  std::string file = {};
  int line = 0;
  bool verified = true;
  std::string condition = {};
  std::string message = {};
};

struct DapThread {
  int id = 0;
  std::string name;
};

struct DapStackFrame {
  int id = 0;
  std::string name;
  std::string file;
  int line = 0;
  int column = 0;
};

struct DapScope {
  std::string name;
  int variables_reference = 0;
  bool expensive = false;
};

struct DapVariable {
  std::string name;
  std::string value;
  std::string type;
  int variables_reference = 0;
  // Nesting level in DapService::variables (0 = straight from a scope), and
  // whether the children below it are shown.
  int depth = 0;
  bool expanded = false;
};

struct DapStoppedEvent {
  std::string reason; // "breakpoint", "step", "pause", "exception"
  std::string description;
  int thread_id = 0;
  bool all_threads_stopped = true;
};

struct DapOutputEvent {
  std::string category; // "console", "stdout", "stderr"
  std::string output;
};
