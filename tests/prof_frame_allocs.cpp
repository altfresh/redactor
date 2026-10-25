// Allocation profile of the app's frames (issue #112 wave 5), macOS only.
// Hooks libmalloc's malloc_logger: every malloc/calloc/realloc on the main
// thread, from our code, libc++, SDL or any C library, is counted per frame
// with its call stack. Opt-in, it takes ~20 s:
//   REDACTOR_PROF=1 unit_tests -v prof_frame_allocs
// PROF_TIME_ONLY=<scenario> runs one scenario long and unhooked, for `sample`.
#include "test_app.hpp"

#ifdef __APPLE__
#include <cxxabi.h>
#include <dlfcn.h>
#include <execinfo.h>
#include <mach-o/dyld.h>
#include <pthread.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

typedef void(malloc_logger_t)(uint32_t type, uintptr_t arg1, uintptr_t arg2, uintptr_t arg3, uintptr_t result, uint32_t skip);
extern "C" malloc_logger_t *malloc_logger;

namespace {

constexpr int kDepth = 28;
constexpr size_t kSlots = 1 << 15;

struct Site
{
  uint64_t hash;
  uint64_t count;
  uint64_t bytes;
  int depth;
  void *frames[kDepth];
};

Site g_sites[kSlots];
bool g_on, g_busy;
uint64_t g_count, g_bytes, g_other_threads, g_dropped;

void _Logger(uint32_t type, uintptr_t, uintptr_t arg2, uintptr_t arg3, uintptr_t result, uint32_t)
{
  if (!g_on || !(type & 2) || (type & 16) || !result) return;  // allocations only, not VM regions
  if (!pthread_main_np()) {
    g_other_threads++;
    return;
  }
  if (g_busy) return;
  g_busy = true;
  uint64_t size = (type & 4) ? arg3 : arg2;  // realloc: (zone, old, size)
  g_count++;
  g_bytes += size;
  void *frames[kDepth];
  int n = backtrace(frames, kDepth);
  uint64_t h = 1469598103934665603ull;
  for (int i = 0; i < n; i++) h = (h ^ (uint64_t)frames[i]) * 1099511628211ull;
  size_t i = h & (kSlots - 1);
  for (size_t probe = 0; probe < kSlots; probe++, i = (i + 1) & (kSlots - 1)) {
    Site &s = g_sites[i];
    if (s.count == 0) {
      s.hash = h;
      s.depth = n;
      memcpy(s.frames, frames, sizeof(void *) * n);
    }
    if (s.hash == h) {
      s.count++;
      s.bytes += size;
      break;
    }
    if (probe == kSlots - 1) g_dropped++;
  }
  g_busy = false;
}

struct Frame
{
  std::string func, where;
  bool ours;  // our code or vendored code linked into the binary, not std:: or the system
};

std::map<void *, Frame> g_symbols;

void _Symbolize(const std::set<void *> &addrs)
{
  const mach_header *exe = _dyld_get_image_header(0);
  char exe_path[4096];
  uint32_t len = sizeof(exe_path);
  _NSGetExecutablePath(exe_path, &len);
  std::vector<void *> in_exe;
  for (void *a : addrs) {
    Dl_info info{};
    if (dladdr(a, &info) && info.dli_fbase == (void *)exe) {
      in_exe.push_back(a);
      continue;
    }
    Frame f;
    int status = 0;
    char *dem = info.dli_sname ? abi::__cxa_demangle(info.dli_sname, nullptr, nullptr, &status) : nullptr;
    f.func = dem ? dem : (info.dli_sname ? info.dli_sname : "?");
    free(dem);
    const char *lib = info.dli_fname ? strrchr(info.dli_fname, '/') : nullptr;
    f.where = lib ? lib + 1 : "?";
    f.ours = false;
    g_symbols[a] = f;
  }
  // atos: "Func(args) (in unit_tests) (File.cpp:12)", one line per address.
  for (size_t at = 0; at < in_exe.size(); at += 400) {
    char buf[32];
    snprintf(buf, sizeof(buf), "0x%lx", (unsigned long)(uintptr_t)exe);
    std::string cmd = "atos -o '" + std::string(exe_path) + "' -l " + buf;
    size_t end = std::min(in_exe.size(), at + 400);
    for (size_t i = at; i < end; i++) {
      // A return address points after the call: look up the call itself.
      snprintf(buf, sizeof(buf), " 0x%lx", (unsigned long)((uintptr_t)in_exe[i] - 1));
      cmd += buf;
    }
    cmd += " 2>/dev/null";  // atos can't read this build's DWARF: names only, no lines
    FILE *p = popen(cmd.c_str(), "r");
    char line[8192];
    for (size_t i = at; i < end && p && fgets(line, sizeof(line), p); i++) {
      std::string s(line);
      if (!s.empty() && s.back() == '\n') s.pop_back();
      Frame f;
      size_t in = s.find(" (in ");
      f.func = in == std::string::npos ? s : s.substr(0, in);
      size_t paren = s.rfind(" (");
      f.where = (paren != std::string::npos && paren > in) ? s.substr(paren + 2, s.size() - paren - 3) : "";
      f.ours = f.func.rfind("std::", 0) != 0 && f.func.rfind("operator new", 0) != 0 &&
               f.func.find("__") != 0 && f.where.find("include/c++") == std::string::npos;
      g_symbols[in_exe[i]] = f;
    }
    if (p) pclose(p);
  }
}

std::string _Short(std::string func)
{
  // Drop argument lists and template arguments to keep a line short.
  std::string out;
  int depth = 0;
  for (char c : func) {
    if (c == '<' || c == '(') depth++;
    if (depth == 0) out += c;
    if ((c == '>' || c == ')') && depth > 0) depth--;
  }
  return out;
}

struct Stats
{
  std::vector<uint64_t> per_frame, bytes_per_frame;
  double ms = 0;  // all frames, hook off
};

void _Report(const char *name, const Stats &st, int top)
{
  std::vector<uint64_t> v = st.per_frame;
  std::sort(v.begin(), v.end());
  uint64_t sum = 0, bytes = 0;
  for (uint64_t c : st.per_frame) sum += c;
  for (uint64_t b : st.bytes_per_frame) bytes += b;
  size_t n = v.size();
  printf("\n==== %s: %zu frames, %.2f ms/frame (unhooked), allocs/frame mean %.1f, median %llu, min %llu, max %llu; KB/frame %.1f; other threads %llu; dropped %llu\n",
         name, n, st.ms / n, (double)sum / n, (unsigned long long)v[n / 2], (unsigned long long)v[0], (unsigned long long)v[n - 1],
         bytes / 1024.0 / n, (unsigned long long)g_other_threads, (unsigned long long)g_dropped);

  std::vector<Site *> sites;
  std::set<void *> addrs;
  for (Site &s : g_sites) {
    if (s.count) sites.push_back(&s);
  }
  for (Site *s : sites) {
    for (int i = 0; i < s->depth; i++) {
      if (!g_symbols.count(s->frames[i])) addrs.insert(s->frames[i]);
    }
  }
  _Symbolize(addrs);

  // Group by the first three of our frames (innermost first): the call site
  // that asked for the memory and the two callers above it.
  struct Group
  {
    uint64_t count = 0, bytes = 0;
  };
  std::map<std::string, Group> groups;
  for (Site *s : sites) {
    std::string key, leaf;
    int taken = 0;
    for (int i = 0; i < s->depth && taken < 3; i++) {
      const Frame &f = g_symbols[s->frames[i]];
      if (f.func.find("_Logger") != std::string::npos) continue;
      if (!f.ours) {
        // The outermost library frame under our first frame: the call we made (TTF_MeasureString, std::string's ctor).
        if (taken == 0 && f.where.find("libsystem_malloc") == std::string::npos && f.func.find("operator new") == std::string::npos &&
            f.where.find("libc++abi") == std::string::npos)
          leaf = _Short(f.func);
        continue;
      }
      key += (taken ? "\n      <- " : "") + _Short(f.func) + "  [" + f.where + "]";
      taken++;
    }
    Group &g = groups[key + "\n      via " + leaf];
    g.count += s->count;
    g.bytes += s->bytes;
  }
  std::map<std::string, Group> cats;
  for (auto &[key, g] : groups) {
    size_t via = key.rfind("via ");
    std::string leaf = key.substr(via + 4);
    const char *cat = leaf.rfind("TTF_", 0) == 0 ? "SDL_ttf (shaping, text objects)"
                      : leaf.rfind("SDL_", 0) == 0 ? "SDL"
                      : key.find("ts_") != std::string::npos ? "tree-sitter"
                      : key.find("cJSON") != std::string::npos ? "cJSON"
                      : "our code (std containers, strings, arrays)";
    cats[cat].count += g.count;
    cats[cat].bytes += g.bytes;
  }
  for (auto &[cat, g] : cats) printf("  %-45s %8.1f/frame %10.1f B/frame\n", cat.c_str(), (double)g.count / n, (double)g.bytes / n);
  printf("\n");
  std::vector<std::pair<std::string, Group>> sorted(groups.begin(), groups.end());
  std::sort(sorted.begin(), sorted.end(), [](auto &a, auto &b) { return a.second.count > b.second.count; });
  for (int i = 0; i < top && i < (int)sorted.size(); i++) {
    auto &[key, g] = sorted[i];
    printf("%6.1f/frame %8.1f B/frame  %s\n", (double)g.count / n, (double)g.bytes / n, key.c_str());
  }
  fflush(stdout);
}

// Runs `step` (which runs one frame) `frames` times, counting each frame.
template <typename Step>
void _Profile(const char *name, int frames, Step step)
{
  if (const char *only = getenv("PROF_TIME_ONLY")) {
    // For a sampling profiler: just run the scenario named, long, unhooked.
    if (strstr(name, only) == name) {
      for (int i = 0; i < frames * 20; i++) step();
    }
    return;
  }
  memset(g_sites, 0, sizeof(g_sites));
  g_other_threads = g_dropped = 0;
  Stats st;
  for (int i = 0; i < frames; i++) {
    g_count = g_bytes = 0;
    g_on = true;
    step();
    g_on = false;
    st.per_frame.push_back(g_count);
    st.bytes_per_frame.push_back(g_bytes);
  }
  // Timed in a second pass without the hook (its backtraces cost more than the frames).
  malloc_logger = nullptr;
  Uint64 t0 = SDL_GetPerformanceCounter();
  for (int i = 0; i < frames; i++) step();
  st.ms = (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency();
  malloc_logger = _Logger;
  _Report(name, st, 400);
}

void _Wheel(TestApp &t, float dy)
{
  SDL_Event e{};
  e.type = SDL_EVENT_MOUSE_WHEEL;
  e.wheel.windowID = t.WindowID();
  e.wheel.y = dy;
  e.wheel.mouse_x = 600;
  e.wheel.mouse_y = 300;
  t.Send(e);
  t.Frames(1);
}

std::string _Source()
{
  std::filesystem::path here(__FILE__);
  return TestApp::ReadFile(here.parent_path().parent_path() / "src/TextEngine/Editor.cpp");
}

} // namespace

void prof_frame_allocs()
{
  if (!getenv("REDACTOR_PROF") && !getenv("PROF_TIME_ONLY")) TestSkip("a profile, not a test: set REDACTOR_PROF=1");
  std::string text = _Source();
  assert(text.size() > 10000);
  TestApp t({{"src/Editor.cpp", text}, {"src/notes.md", "# Notes\n\nSome *text*.\n"}, {"README.md", "hello\n"}}, "src/Editor.cpp");
  assert(t.FramesUntil([&] { return t.ActiveEditor() != nullptr; }));
  SDL_SetRenderVSync(t.Window().sdl_renderer, 0);  // time the frames, not the display
  t.Frames(120);  // glyph caches, highlighting, the git baseline
  if (!getenv("PROF_TIME_ONLY")) malloc_logger = _Logger;

  // Sanity: the hook sees libc++ allocations.
  g_count = 0;
  g_on = true;
  { std::vector<std::string> probe(100, std::string(64, 'x')); }
  g_on = false;
  printf("hook check: %llu allocations for 100 strings (expect >= 100)\n", (unsigned long long)g_count);

  _Profile("idle (C++ file open, nothing happening)", 300, [&] { t.Frames(1); });
  _Profile("scroll (one wheel notch per frame)", 150, [&] { _Wheel(t, -1); });
  _Profile("cursor down (arrow key per frame)", 150, [&] { t.Key(SDLK_DOWN); });
  _Profile("typing (one char per frame)", 150, [&] { t.Type("x"); });
  t.Command("workbench.action.commandPalette");
  t.Frames(10);
  _Profile("command palette open, idle", 150, [&] { t.Frames(1); });
  _Profile("command palette, typing filter", 30, [&] { t.Type("e"); });
  t.Key(SDLK_ESCAPE);
  malloc_logger = nullptr;
}
REGISTER_TEST(prof_frame_allocs);
#endif
