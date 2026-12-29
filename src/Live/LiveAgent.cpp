// The part of the live engine that runs inside the program being edited. It is
// preloaded into it (LD_PRELOAD), so the program needs no changes, and it
// must stay out of its way: libc only, one thread, no signals, no STL.

#include "LiveProtocol.hpp"

#if defined(__linux__) && defined(__x86_64__)

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <linux/membarrier.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

// The debugger interface for generated code that gdb and lldb both know:
// they put a breakpoint on __jit_debug_register_code and read the descriptor.
extern "C"
{
  enum JitAction : U32 { JIT_NOACTION = 0, JIT_REGISTER_FN, JIT_UNREGISTER_FN };

  struct jit_code_entry
  {
    jit_code_entry *next_entry;
    jit_code_entry *prev_entry;
    const char *symfile_addr;
    U64 symfile_size;
  };

  struct jit_descriptor
  {
    U32 version;
    U32 action_flag;
    jit_code_entry *relevant_entry;
    jit_code_entry *first_entry;
  };

  __attribute__((visibility("default"), noinline)) void __jit_debug_register_code()
  {
    __asm__ volatile("" ::: "memory");
  }
  __attribute__((visibility("default"))) jit_descriptor __jit_debug_descriptor = {1, 0, nullptr, nullptr};

  void __register_frame(void *) __attribute__((weak));
}

namespace
{

constexpr U64 ARENA_SIZE = 256ull << 20;

int agent_socket = -1;
U64 arena = 0;

bool ReadAll(void *to, UZ size)
{
  U8 *at = (U8 *)to;
  while (size) {
    ssize_t got = read(agent_socket, at, size);
    if (got < 0 && errno == EINTR) continue;
    if (got <= 0) return false;
    at += got;
    size -= (UZ)got;
  }
  return true;
}

bool WriteAll(const void *from, UZ size)
{
  const U8 *at = (const U8 *)from;
  while (size) {
    ssize_t put = send(agent_socket, at, size, MSG_NOSIGNAL);
    if (put < 0 && errno == EINTR) continue;
    if (put <= 0) return false;
    at += put;
    size -= (UZ)put;
  }
  return true;
}

bool Send(U32 type, const void *body, U32 size)
{
  LiveMsg msg = {type, size};
  return WriteAll(&msg, sizeof msg) && WriteAll(body, size);
}

struct ExeSpan
{
  U64 base = 0;
  U64 low = 0;
  U64 high = 0;
};

int FindExe(dl_phdr_info *info, size_t, void *out)
{
  ExeSpan *span = (ExeSpan *)out;
  span->base = info->dlpi_addr;
  span->low = ~0ull;
  for (int i = 0; i < info->dlpi_phnum; i++) {
    const auto &ph = info->dlpi_phdr[i];
    if (ph.p_type != PT_LOAD) continue;
    U64 from = info->dlpi_addr + ph.p_vaddr;
    if (from < span->low) span->low = from;
    if (from + ph.p_memsz > span->high) span->high = from + ph.p_memsz;
  }
  return 1; // the first one is the executable
}

// Below the executable first: the heap grows up from its end.
U64 ReserveArena(const ExeSpan &exe)
{
  constexpr U64 step = 16ull << 20;
  constexpr U64 reach = 0x70000000ull; // of a 32-bit displacement, with room to spare
  for (int side = 0; side < 2; side++) {
    for (U64 away = 0; away < reach; away += step) {
      U64 at = 0;
      if (side == 0) {
        U64 need = away + ARENA_SIZE + 0x10000;
        if (exe.low < need || exe.high - (exe.low - need) > reach) break;
        at = exe.low - need;
      } else {
        at = exe.high + away + (512ull << 20);
        if (at + ARENA_SIZE - exe.low > reach) break;
      }
      at &= ~0xffffull;
      if (at < 0x10000) break;
      void *got = mmap((void *)at, ARENA_SIZE, PROT_NONE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
      if (got == (void *)at) return at;
      if (got != MAP_FAILED) munmap(got, ARENA_SIZE);
    }
  }
  return 0;
}

// Live builds start every function with a 5-byte nop (-fpatchable-function-entry=5),
// a single instruction, so no thread can ever be stopped in the middle of what
// this replaces, and an aligned 8-byte store swaps it in one go.
const char *CheckRedirect(const LiveRedirect &redirect)
{
  static const U8 nop5[] = {0x0f, 0x1f, 0x44, 0x00}; // and a displacement, which varies
  U8 *entry = (U8 *)redirect.from;
  if (redirect.from & 7) return "the old function isn't aligned";
  if (memcmp(entry, nop5, sizeof nop5) != 0 && entry[0] != 0xe9) return "the old function has no patchable entry";

  I64 delta = (I64)redirect.to - (I64)(redirect.from + 5);
  if (delta != (I32)delta) return "the new function is out of a jump's reach";
  // Tried now, so that it can't be the reason to stop halfway.
  void *page = (void *)(redirect.from & ~4095ull);
  if (mprotect(page, 4096, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return "can't make the old function writable";
  mprotect(page, 4096, PROT_READ | PROT_EXEC);
  return nullptr;
}

const char *Redirect(const LiveRedirect &redirect)
{
  U8 *entry = (U8 *)redirect.from;
  I32 rel = (I32)((I64)redirect.to - (I64)(redirect.from + 5));
  U64 page = redirect.from & ~4095ull;
  if (mprotect((void *)page, 4096, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return "can't make the old function writable";
  U64 word;
  memcpy(&word, entry, 8);
  U8 *bytes = (U8 *)&word;
  bytes[0] = 0xe9;
  memcpy(bytes + 1, &rel, 4);
  __atomic_store_n((U64 *)entry, word, __ATOMIC_SEQ_CST);
  mprotect((void *)page, 4096, PROT_READ | PROT_EXEC);
  return nullptr;
}

// Whether it's mapped, and whether that is writable already.
bool Writable(U64 address, U64 size, bool &was)
{
  int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  char line[512];
  UZ have = 0;
  bool found = false;
  char c;
  char buffer[4096];
  ssize_t got;
  while (!found && (got = read(fd, buffer, sizeof buffer)) > 0) {
    for (ssize_t i = 0; i < got && !found; i++) {
      c = buffer[i];
      if (c != '\n') {
        if (have < sizeof line - 1) line[have++] = c;
        continue;
      }
      line[have] = 0;
      have = 0;
      char *at = line;
      U64 from = strtoull(at, &at, 16);
      U64 to = *at == '-' ? strtoull(at + 1, &at, 16) : 0;
      if (address < from || address + size > to) continue;
      found = true;
      was = at[2] == 'w'; // " rw-p"
    }
  }
  close(fd);
  return found;
}

const char *CheckWrite(const LiveWrite &write)
{
  bool writable = false;
  if (!Writable(write.to, write.size, writable)) return "a variable to change isn't in memory";
  if (writable) return nullptr;
  U64 page = write.to & ~4095ull;
  UZ span = ((write.to + write.size + 4095) & ~4095ull) - page;
  if (mprotect((void *)page, span, PROT_READ | PROT_WRITE) != 0) return "can't make a constant writable";
  mprotect((void *)page, span, PROT_READ);
  return nullptr;
}

const char *Write(const LiveWrite &write)
{
  bool writable = false;
  if (!Writable(write.to, write.size, writable)) return "a variable to change isn't in memory";
  U64 page = write.to & ~4095ull;
  UZ span = ((write.to + write.size + 4095) & ~4095ull) - page;
  if (!writable && mprotect((void *)page, span, PROT_READ | PROT_WRITE) != 0) return "can't make a constant writable";
  if (write.size == 8 && !(write.to & 7)) __atomic_store_n((U64 *)write.to, *(U64 *)write.from, __ATOMIC_SEQ_CST);
  else if (write.size == 4 && !(write.to & 3)) __atomic_store_n((U32 *)write.to, *(U32 *)write.from, __ATOMIC_SEQ_CST);
  else memcpy((void *)write.to, (const void *)write.from, write.size);
  if (!writable) mprotect((void *)page, span, PROT_READ);
  return nullptr;
}

// Reads the message's parts in order. Everything is looked at before anything of the
// program's is touched: a patch is applied as a whole or not at all.
struct Reader
{
  const U8 *at;
  const U8 *end;
  bool ok = true;

  const U8 *Take(UZ size)
  {
    if ((UZ)(end - at) < size) { ok = false; return nullptr; }
    const U8 *part = at;
    at += size;
    return part;
  }
  template <typename T>
  T Get()
  {
    T value = {};
    if (const U8 *part = Take(sizeof value)) memcpy(&value, part, sizeof value);
    return value;
  }
};

void TellDebugger(const U8 *object, U64 size)
{
  // Never freed: the debugger may read it for as long as the program lives.
  jit_code_entry *entry = (jit_code_entry *)calloc(1, sizeof(jit_code_entry) + size);
  if (!entry) return;
  memcpy(entry + 1, object, size);
  entry->symfile_addr = (const char *)(entry + 1);
  entry->symfile_size = size;
  entry->next_entry = __jit_debug_descriptor.first_entry;
  if (entry->next_entry) entry->next_entry->prev_entry = entry;
  __jit_debug_descriptor.first_entry = entry;
  __jit_debug_descriptor.relevant_entry = entry;
  __jit_debug_descriptor.action_flag = JIT_REGISTER_FN;
  __jit_debug_register_code();
  __jit_debug_descriptor.action_flag = JIT_NOACTION;
}

const char *Apply(const U8 *body, UZ size)
{
  Reader read = {body, body + size};
  LiveApply apply = read.Get<LiveApply>();
  for (U32 i = 0; i < apply.segment_count && read.ok; i++) {
    LiveSegment seg = read.Get<LiveSegment>();
    const U8 *bytes = read.Take(seg.size);
    if (!bytes) break;
    if (seg.address < arena || seg.address + seg.size > arena + ARENA_SIZE) return "segment outside the arena";
    U64 mapped = (seg.size + 4095) & ~4095ull;
    if (mapped == 0) continue;
    if (mprotect((void *)seg.address, mapped, PROT_READ | PROT_WRITE) != 0) return "can't map the new code";
    memcpy((void *)seg.address, bytes, seg.size);
    int prot = seg.prot == LIVE_PROT_EXEC ? PROT_READ | PROT_EXEC : seg.prot == LIVE_PROT_WRITE ? PROT_READ | PROT_WRITE : PROT_READ;
    if (mprotect((void *)seg.address, mapped, prot) != 0) return "can't protect the new code";
  }
  Reader writes = read;
  for (U32 i = 0; i < apply.write_count && read.ok; i++) {
    LiveWrite write = read.Get<LiveWrite>();
    const U8 *expected = read.Take(write.expected);
    if (!expected) break;
    if (const char *error = CheckWrite(write)) return error;
    if (write.expected && memcmp((const void *)write.to, expected, write.expected) != 0) {
      return "\x01"; // the engine knows its name
    }
  }
  Reader frames = read;
  read.Take((UZ)apply.frame_count * 8);
  Reader constructors = read;
  read.Take((UZ)apply.constructor_count * 8);
  Reader redirects = read;
  for (U32 i = 0; i < apply.redirect_count && read.ok; i++) {
    LiveRedirect redirect = read.Get<LiveRedirect>();
    if (!read.ok) break;
    if (const char *error = CheckRedirect(redirect)) return error;
  }
  Reader debug = read;
  for (U32 i = 0; i < apply.debug_count; i++) read.Take(read.Get<U64>());
  if (!read.ok) return "short message";

  for (U32 i = 0; i < apply.frame_count; i++) {
    U64 frame = frames.Get<U64>();
    if (__register_frame) __register_frame((void *)frame);
  }
  // Before the switch, so a breakpoint in the new code is in place when it first runs.
  for (U32 i = 0; i < apply.debug_count; i++) {
    U64 length = debug.Get<U64>();
    TellDebugger(debug.Take(length), length);
  }
  // New variables are ready before anything can use them.
  for (U32 i = 0; i < apply.constructor_count; i++) ((void (*)())constructors.Get<U64>())();
  for (U32 i = 0; i < apply.write_count; i++) {
    LiveWrite write = writes.Get<LiveWrite>();
    writes.Take(write.expected);
    if (const char *error = Write(write)) return error;
  }
  for (U32 i = 0; i < apply.redirect_count; i++) {
    if (const char *error = Redirect(redirects.Get<LiveRedirect>())) return error;
  }
  // The other cores drop whatever they had already fetched of the old entries.
  syscall(SYS_membarrier, MEMBARRIER_CMD_PRIVATE_EXPEDITED_SYNC_CORE, 0, 0);
  return nullptr;
}

void *AgentThread(void *)
{
  LiveMsg msg;
  while (ReadAll(&msg, sizeof msg)) {
    U8 *body = (U8 *)malloc((UZ)msg.size + 1);
    if (!body || !ReadAll(body, msg.size)) { free(body); break; }
    body[msg.size] = 0;
    if (msg.type == LIVE_MSG_RESOLVE) {
      U32 count = 0;
      for (U32 i = 0; i < msg.size; i++) count += body[i] == 0;
      U64 *found = (U64 *)calloc(count + 1, sizeof(U64));
      const char *name = (const char *)body;
      for (U32 i = 0; i < count; i++) {
        found[i] = (U64)dlsym(RTLD_DEFAULT, name);
        name += strlen(name) + 1;
      }
      Send(LIVE_MSG_RESOLVED, found, count * (U32)sizeof(U64));
      free(found);
    } else if (msg.type == LIVE_MSG_APPLY) {
      LiveApplied applied = {};
      const char *error = Apply(body, msg.size);
      applied.ok = error == nullptr;
      if (error) strncpy(applied.error, error, sizeof applied.error - 1);
      Send(LIVE_MSG_APPLIED, &applied, sizeof applied);
    }
    free(body);
  }
  close(agent_socket);
  return nullptr;
}

__attribute__((constructor)) void StartAgent()
{
  const char *path = getenv("REDACTOR_LIVE_SOCKET");
  if (!path) return;
  // A shell or a script on the way to the program: leave it all for the program.
  const char *program = getenv("REDACTOR_LIVE_PROGRAM");
  char self[4096];
  ssize_t length = readlink("/proc/self/exe", self, sizeof self - 1);
  if (length <= 0 || !program) return;
  self[length] = 0;
  if (strcmp(self, program) != 0) return;

  sockaddr_un address = {};
  address.sun_family = AF_UNIX;
  if (strlen(path) >= sizeof address.sun_path) return;
  strcpy(address.sun_path, path);
  // What the program starts isn't being edited.
  unsetenv("REDACTOR_LIVE_SOCKET");
  unsetenv("REDACTOR_LIVE_PROGRAM");
  const char *preload = getenv("REDACTOR_LIVE_PRELOAD");
  if (preload && *preload) setenv("LD_PRELOAD", preload, 1);
  else unsetenv("LD_PRELOAD");
  unsetenv("REDACTOR_LIVE_PRELOAD");

  agent_socket = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (agent_socket < 0) return;
  if (connect(agent_socket, (sockaddr *)&address, sizeof address) != 0) {
    close(agent_socket);
    return;
  }

  ExeSpan exe;
  dl_iterate_phdr(FindExe, &exe);
  arena = ReserveArena(exe);
  syscall(SYS_membarrier, MEMBARRIER_CMD_REGISTER_PRIVATE_EXPEDITED_SYNC_CORE, 0, 0);
  LiveHello hello = {(U64)getpid(), exe.base, arena, arena ? ARENA_SIZE : 0};
  Send(LIVE_MSG_HELLO, &hello, sizeof hello);

  // The program's signals are for its own threads.
  sigset_t all, before;
  sigfillset(&all);
  pthread_sigmask(SIG_SETMASK, &all, &before);
  pthread_t thread;
  if (pthread_create(&thread, nullptr, AgentThread, nullptr) == 0) pthread_detach(thread);
  pthread_sigmask(SIG_SETMASK, &before, nullptr);
}

} // namespace

#endif
