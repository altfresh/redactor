#include "test_runner.hpp"
#include "test_common.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#define TEST_RUNNER_POSIX 1
#endif

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

struct Options
{
  std::string filter;
  bool list = false;
  bool fork = true;
  bool verbose = false;
  bool keep_tmp = false;
  int jobs = 1;
  double timeout_s = 120;
};

enum class Outcome { Pass, Fail, Skip };

struct Result
{
  Outcome outcome = Outcome::Pass;
  double ms = 0;
  std::string detail;  // why it failed or was skipped
  std::string output;  // the test's captured stdout/stderr (fork mode)
};

// A forked test exits with this code after TestSkip.
constexpr int kSkipExit = 77;

double _MsSince(Clock::time_point start)
{
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

std::string _ReadFile(const fs::path &path)
{
  std::ifstream in(path, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

std::string _SafeName(size_t index, const std::string &name)
{
  char prefix[16];
  std::snprintf(prefix, sizeof prefix, "%03zu-", index);
  return prefix + name;
}

#ifdef TEST_RUNNER_POSIX
// Points TMPDIR, HOME and the XDG dirs into `dir`, so a test neither reads the
// developer's real config (git identity, gpg signing, redactor.toml) nor
// collides with another test's temp files.
void _EnterSandbox(const fs::path &dir)
{
  // Kept for the opt-in tests that need the real login (test_real_agent).
  if (!getenv("REDACTOR_TEST_REAL_HOME") && getenv("HOME")) setenv("REDACTOR_TEST_REAL_HOME", getenv("HOME"), 1);
  fs::path home = dir / "home";
  fs::path tmp = dir / "tmp";
  fs::create_directories(tmp);
  fs::create_directories(home / ".config");
  {
    std::ofstream git(home / ".gitconfig");
    git << "[user]\n\tname = Redactor Tests\n\temail = tests@redactor.invalid\n"
        << "[commit]\n\tgpgsign = false\n[tag]\n\tgpgsign = false\n"
        << "[init]\n\tdefaultBranch = main\n";
  }
  setenv("TMPDIR", tmp.c_str(), 1);
  setenv("HOME", home.c_str(), 1);
  setenv("XDG_CONFIG_HOME", (home / ".config").c_str(), 1);
  setenv("XDG_DATA_HOME", (home / ".local/share").c_str(), 1);
  setenv("XDG_STATE_HOME", (home / ".local/state").c_str(), 1);
  setenv("XDG_CACHE_HOME", (home / ".cache").c_str(), 1);
  setenv("GIT_CONFIG_NOSYSTEM", "1", 1);
  // git may reach local repositories only: a test that ends up in a real
  // checkout can't push, pull or fetch over the network.
  setenv("GIT_CONFIG_COUNT", "2", 1);
  setenv("GIT_CONFIG_KEY_0", "protocol.allow", 1);
  setenv("GIT_CONFIG_VALUE_0", "never", 1);
  setenv("GIT_CONFIG_KEY_1", "protocol.file.allow", 1);
  setenv("GIT_CONFIG_VALUE_1", "always", 1);
  setenv("GIT_TERMINAL_PROMPT", "0", 1);
  // Nothing a test does may reach the developer's desktop: a native file
  // dialog goes through the session bus to the desktop portal (and stays open
  // on screen after the test), and a window would open on the real display.
  unsetenv("DBUS_SESSION_BUS_ADDRESS");
  unsetenv("DISPLAY");
  unsetenv("WAYLAND_DISPLAY");
}
#endif

Result _RunInProcess(const TestCase &test)
{
  Result r;
  auto start = Clock::now();
  try {
    test.func();
  } catch (const TestSkipped &skip) {
    r.outcome = Outcome::Skip;
    r.detail = skip.reason;
  } catch (const std::exception &e) {
    r.outcome = Outcome::Fail;
    r.detail = e.what();
  } catch (...) {
    r.outcome = Outcome::Fail;
    r.detail = "unknown exception thrown";
  }
  r.ms = _MsSince(start);
  return r;
}

void _PrintIndented(std::ostream &out, const std::string &text)
{
  std::istringstream lines(text);
  std::string line;
  while (std::getline(lines, line)) out << "    | " << line << "\n";
}

struct Summary
{
  int passed = 0;
  int failed = 0;
  std::vector<std::string> failed_names;
  std::vector<std::string> skipped;  // "name: reason"
};

void _Report(Summary &sum, const Options &opt, const TestCase &test, const Result &r, const fs::path &dir)
{
  switch (r.outcome) {
  case Outcome::Pass:
    std::cout << "[ PASS ] " << test.name << " (" << r.ms << " ms)\n";
    if (opt.verbose) _PrintIndented(std::cout, r.output);
    sum.passed++;
    break;
  case Outcome::Skip:
    std::cout << "[ SKIP ] " << test.name << ": " << r.detail << "\n";
    if (opt.verbose) _PrintIndented(std::cout, r.output);
    sum.skipped.push_back(test.name + ": " + r.detail);
    break;
  case Outcome::Fail:
    std::cout << "[ FAIL ] " << test.name << " (" << r.ms << " ms): " << r.detail << "\n";
    _PrintIndented(std::cout, r.output);
    if (!dir.empty()) std::cout << "    files kept in " << dir.string() << "\n";
    sum.failed++;
    sum.failed_names.push_back(test.name);
    break;
  }
  std::cout.flush();
}

#ifdef TEST_RUNNER_POSIX
volatile sig_atomic_t g_interrupted = 0;

void _OnInterrupt(int) { g_interrupted = 1; }

// Runs `test` in a forked child, in its own process group (so a timeout also
// kills anything it spawned), with output going to <dir>/output.log.
pid_t _Spawn(const TestCase &test, const fs::path &dir)
{
  fs::create_directories(dir);
  std::cout.flush();
  std::cerr.flush();
  std::fflush(nullptr);
  pid_t pid = fork();
  if (pid != 0) {
    if (pid > 0) setpgid(pid, pid);
    return pid;
  }

  setpgid(0, 0);
  signal(SIGINT, SIG_DFL);
  signal(SIGTERM, SIG_DFL);
  int out = open((dir / "output.log").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  int null_in = open("/dev/null", O_RDONLY);
  if (out >= 0) {
    dup2(out, STDOUT_FILENO);
    dup2(out, STDERR_FILENO);
    close(out);
  }
  if (null_in >= 0) {
    dup2(null_in, STDIN_FILENO);
    close(null_in);
  }
  // A file is fully buffered: what a test printed before a failed assert()
  // aborted it would be lost.
  setvbuf(stdout, nullptr, _IONBF, 0);
  _EnterSandbox(dir);

  Result r = _RunInProcess(test);
  if (r.outcome == Outcome::Skip) {
    std::ofstream(dir / "skip_reason") << r.detail;
    std::exit(kSkipExit);
  }
  if (r.outcome == Outcome::Fail) {
    std::cerr << "\n" << r.detail << "\n";
    std::exit(1);
  }
  // A normal exit, not _exit: coverage data and LeakSanitizer's report are
  // written by exit handlers.
  std::exit(0);
}

Result _Collect(int status, bool timed_out, const Options &opt, double ms, const fs::path &dir)
{
  Result r;
  r.ms = ms;
  r.output = _ReadFile(dir / "output.log");
  if (timed_out) {
    r.outcome = Outcome::Fail;
    r.detail = "timed out after " + std::to_string(static_cast<int>(opt.timeout_s)) + " s";
  } else if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
    r.outcome = Outcome::Pass;
  } else if (WIFEXITED(status) && WEXITSTATUS(status) == kSkipExit) {
    r.outcome = Outcome::Skip;
    r.detail = _ReadFile(dir / "skip_reason");
  } else if (WIFEXITED(status)) {
    r.outcome = Outcome::Fail;
    r.detail = "exit code " + std::to_string(WEXITSTATUS(status));
  } else if (WIFSIGNALED(status)) {
    r.outcome = Outcome::Fail;
    r.detail = "killed by signal " + std::to_string(WTERMSIG(status)) + " (" + strsignal(WTERMSIG(status)) + ")";
  } else {
    r.outcome = Outcome::Fail;
    r.detail = "unknown wait status";
  }
  return r;
}

bool _RunForked(const std::vector<const TestCase *> &tests, const Options &opt, const fs::path &root, Summary &sum)
{
  struct Running
  {
    const TestCase *test;
    pid_t pid;
    Clock::time_point start;
    fs::path dir;
    bool timed_out = false;
  };

  signal(SIGINT, _OnInterrupt);
  signal(SIGTERM, _OnInterrupt);

  std::vector<Running> running;
  size_t next = 0;
  while (next < tests.size() || !running.empty()) {
    if (g_interrupted) {
      for (const Running &run : running) kill(-run.pid, SIGKILL);
      while (waitpid(-1, nullptr, 0) > 0) {}
      std::cout << "Interrupted.\n";
      return false;
    }

    while (running.size() < static_cast<size_t>(opt.jobs) && next < tests.size()) {
      const TestCase *test = tests[next];
      fs::path dir = root / _SafeName(next, test->name);
      next++;
      pid_t pid = _Spawn(*test, dir);
      if (pid < 0) {
        Result r;
        r.outcome = Outcome::Fail;
        r.detail = std::string("fork failed: ") + std::strerror(errno);
        _Report(sum, opt, *test, r, dir);
        continue;
      }
      running.push_back({test, pid, Clock::now(), dir});
    }

    int status = 0;
    pid_t done = waitpid(-1, &status, WNOHANG);
    if (done > 0) {
      for (size_t i = 0; i < running.size(); i++) {
        if (running[i].pid != done) continue;
        Running run = running[i];
        running.erase(running.begin() + static_cast<long>(i));
        // Whatever the test started and left running goes with it.
        kill(-run.pid, SIGKILL);
        Result r = _Collect(status, run.timed_out, opt, _MsSince(run.start), run.dir);
        _Report(sum, opt, *run.test, r, r.outcome == Outcome::Fail ? run.dir : fs::path());
        if (r.outcome != Outcome::Fail && !opt.keep_tmp) {
          std::error_code ec;
          fs::remove_all(run.dir, ec);
        }
        break;
      }
      continue;
    }

    for (Running &run : running) {
      if (!run.timed_out && _MsSince(run.start) > opt.timeout_s * 1000) {
        run.timed_out = true;
        kill(-run.pid, SIGKILL);
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return true;
}
#endif

void _RunSequential(const std::vector<const TestCase *> &tests, const Options &opt, const fs::path &root, Summary &sum)
{
  for (size_t i = 0; i < tests.size(); i++) {
    const TestCase &test = *tests[i];
    fs::path dir;
#ifdef TEST_RUNNER_POSIX
    dir = root / _SafeName(i, test.name);
    _EnterSandbox(dir);
#else
    (void)root;
#endif
    Result r = _RunInProcess(test);
    _Report(sum, opt, test, r, r.outcome == Outcome::Fail ? dir : fs::path());
  }
}

void _PrintHelp(const char *argv0)
{
  std::cout << "Redactor Unit Test Runner\n"
            << "Usage: " << argv0 << " [options] [filter]\n\n"
            << "Options:\n"
            << "  --test=<filter>       Run tests whose name contains <filter>\n"
            << "  --list                List the registered tests (honours the filter)\n"
            << "  -j<N>, --jobs=<N>     Run N tests at once (-j alone: one per core)\n"
            << "  --timeout=<seconds>   Fail a test that runs longer (default 120)\n"
            << "  --no-fork             Run tests in this process, one after another\n"
            << "                        (for a debugger; a failed assert ends the run)\n"
            << "  -v, --verbose         Show every test's output, not only failures'\n"
            << "  --keep-tmp            Keep each test's temp dir, not only failures'\n"
            << "  --benchmark           Run performance microbenchmarks\n"
            << "  --benchmark-output=<path>\n"
            << "                        Also write benchmark results as JSON to <path>\n"
            << "  --help, -h            Show this help message\n\n"
            << "Each test gets its own TMPDIR, HOME and XDG dirs. On Linux and macOS\n"
            << "it also runs in its own process, so a failed assert(), crash or hang\n"
            << "fails only that test.\n";
}

bool _ParseArgs(int argc, char **argv, Options &opt)
{
  for (int i = 1; i < argc; ++i) {
    std::string_view arg(argv[i]);
    if (arg == "--help" || arg == "-h") {
      _PrintHelp(argv[0]);
      std::exit(0);
    } else if (arg == "--list") {
      opt.list = true;
    } else if (arg == "--no-fork") {
      opt.fork = false;
    } else if (arg == "-v" || arg == "--verbose") {
      opt.verbose = true;
    } else if (arg == "--keep-tmp") {
      opt.keep_tmp = true;
    } else if (arg == "-j" || arg == "--jobs") {
      opt.jobs = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    } else if (arg.rfind("-j", 0) == 0 || arg.rfind("--jobs=", 0) == 0) {
      std::string n(arg.substr(arg[1] == 'j' ? 2 : 7));
      opt.jobs = std::max(1, std::atoi(n.c_str()));
    } else if (arg.rfind("--timeout=", 0) == 0) {
      opt.timeout_s = std::atof(std::string(arg.substr(10)).c_str());
    } else if (arg.rfind("--test=", 0) == 0) {
      opt.filter = arg.substr(7);
    } else if (!arg.empty() && arg[0] != '-') {
      opt.filter = arg;
    } else {
      std::cerr << "Unknown option: " << arg << " (see --help)\n";
      return false;
    }
  }
#ifndef TEST_RUNNER_POSIX
  opt.fork = false;
#endif
  if (!opt.fork) opt.jobs = 1;
  return true;
}

} // namespace

int RunTests(int argc, char **argv)
{
  Options opt;
  if (!_ParseArgs(argc, argv, opt)) return 2;

  std::vector<const TestCase *> selected;
  for (const TestCase &t : TestRegistry::Instance().GetTests()) {
    if (opt.filter.empty() || t.name.find(opt.filter) != std::string::npos) selected.push_back(&t);
  }
  size_t filtered_out = TestRegistry::Instance().GetTests().size() - selected.size();

  if (opt.list) {
    std::cout << "Registered tests (" << selected.size() << " listed):\n";
    for (const TestCase *t : selected) std::cout << "  - " << t->name << "\n";
    return 0;
  }

  // Taken before any test changes TMPDIR.
  fs::path root = fs::temp_directory_path() / ("redactor-tests-" + std::to_string(
#ifdef TEST_RUNNER_POSIX
    getpid()
#else
    std::chrono::system_clock::now().time_since_epoch().count()
#endif
  ));
  std::error_code ec;
  fs::remove_all(root, ec);
  fs::create_directories(root);

  std::cout << "==================================================\n";
  std::cout << "Running Redactor Unit Tests";
  if (!opt.filter.empty()) std::cout << " (filter: \"" << opt.filter << "\")";
  if (opt.jobs > 1) std::cout << " with " << opt.jobs << " jobs";
  if (!opt.fork) std::cout << " in-process";
  std::cout << "\n==================================================\n";

  auto total_start = Clock::now();
  Summary sum;
  bool completed = true;
#ifdef TEST_RUNNER_POSIX
  if (opt.fork) completed = _RunForked(selected, opt, root, sum);
  else _RunSequential(selected, opt, root, sum);
#else
  _RunSequential(selected, opt, root, sum);
#endif
  double total_ms = _MsSince(total_start);

  std::cout << "==================================================\n";
  std::cout << "Test Summary: " << sum.passed << " passed, " << sum.failed << " failed, "
            << sum.skipped.size() << " skipped";
  if (filtered_out > 0) std::cout << ", " << filtered_out << " filtered out";
  std::cout << " in " << total_ms << " ms\n";
  for (const std::string &s : sum.skipped) std::cout << "  skipped " << s << "\n";
  for (const std::string &name : sum.failed_names) std::cout << "  FAILED " << name << "\n";

  if (sum.failed == 0 && !opt.keep_tmp) fs::remove_all(root, ec);
  else std::cout << "Test files kept in " << root.string() << "\n";

  if (!completed) return 130;
  if (sum.failed == 0) {
    std::cout << "ALL TESTS PASSED SUCCESSFULLY!\n";
    std::cout << "==================================================\n";
    return 0;
  }
  std::cout << "TEST RUN FAILED!\n";
  std::cout << "==================================================\n";
  return 1;
}
