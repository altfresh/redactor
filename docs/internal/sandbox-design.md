# Sandbox design for `redactor --serve`, plugins and spawned processes

Status: **proposal for review, no code yet.** Decisions are listed in section 9.
Reading time: about 15 minutes.

## 0. Summary

- **The boundary between users stays the container (or a separate OS
  user).** The editor does not try to host several tenants in one process.
- **Inside one workspace, protection comes from three layers:**
  1. **Path confinement done right.** Every workspace file operation goes
     through one root directory fd with `openat2(RESOLVE_BENEATH)`. Today a
     path is checked by name and then opened by name again.
  2. **One spawn broker.** Every child process is started through it, with
     a scrubbed environment, no inherited fds, and a named profile.
  3. **Per-profile OS confinement.**
     - Linux: Landlock, a seccomp denylist and `no_new_privs`.
     - Windows: job objects, plus AppContainer for plugin tasks.
     - macOS: Seatbelt, opt-in.
- **Namespaces are left out of v1.** Docker's default seccomp profile and
  Ubuntu's AppArmor policy block unprivileged user namespaces. Landlock and
  seccomp work unprivileged in both.
- **Plugins run in-process** (Umka, Lua, QuickJS, wasm3). An OS sandbox
  cannot separate a plugin from the editor. "Sandboxing a plugin" therefore
  means confining its **host-API calls** and **the processes it spawns**. A
  VM escape still owns the editor; only an out-of-process plugin host
  (ROADMAP #15) stops that.
- **Phase 1 needs no kernel features.** It fixes the real holes in section
  1.5, several of which were checked against the code.

## 1. What the code does today

### 1.1 Process creation: four mechanisms, no single helper

`src/Basics/PosixSpawnShim.hpp` is an Android fallback, not a spawn helper.

| Spawner | Mechanism | Where |
|---|---|---|
| Terminal (desktop and `term.start`) | `openpty` + `fork` + `execve` of `$SHELL` | `src/Terminal/Teletype_Unix.cpp` (env from `environ`; closes fds ≥ 3 with `close_range`) |
| Terminal (Windows) | `CreateProcessW` + ConPTY | `src/Terminal/Teletype_Win32.cpp` |
| LSP, DAP adapter, ACP agent | `SDL_CreateProcessWithProperties` in `JsonRpc` | `src/Rpc/JsonRpc.cpp` |
| Git | `posix_spawnp("git")`; `SDL_CreateProcess` on Windows | `src/Services/GitService.cpp` (env copied from `environ`) |
| `gh` CLI | `posix_spawnp` / `SDL_CreateProcess` | `src/Services/GhCli.cpp` |
| Plugin `tasks` | `posix_spawnp(argv[0])` with `environ`; Windows `CreateProcessA(..., bInheritHandles=TRUE)` | `src/Ext/TaskHost.cpp` |
| URLs | `SDL_OpenURL` | desktop only |

Where each program comes from:

- **LSP commands:** built-ins or the **user** config, never the workspace.
- **DAP adapters:** fixed names. In `--serve` the `program` must resolve
  inside the workspace.
- **Plugin tasks:** any program, any arguments, any cwd.

### 1.2 Plugins and consent

`src/Ext/Capability.hpp`:

- The manifest's `permissions` become a `CapabilitySet`: git, github, tasks,
  sqlite, storage, files, editor, ui.
- `ConsentGate` asks once per session for each pair of plugin and
  capability.
- `trusted` plugins (`git`, `sqlite`, `umka-lessons`) skip the prompt.
- Plugins load only from the bundled resource directory. A "malicious
  plugin" today is therefore a compromised bundled one or a future
  installable one.

The VMs are already cut down: Umka without file system or native libraries,
Lua without `io`, `debug` or loaders.

Holes in the host API:

- **SQLite** accepts absolute paths and creates their parent folders
  (`src/Ext/SqliteHostApi.cpp`, `Open`). SQL `ATTACH` reaches any file too.
- **Storage and plugin config** live in `<workspace>/.redactor/plugins/<name>`,
  so a repository can plant a plugin's config.
- **`files`:** `ReadProjectText` checks with `weakly_canonical` and then
  reads by path, which is a TOCTOU.
- **Tasks:** after consent, any command runs with the full environment.

### 1.3 `fs.*` confinement

How `ResolveWorkspacePath` works:

1. `weakly_canonical(root)`.
2. `weakly_canonical(candidate)`.
3. A `lexically_relative` check.
4. It returns a **string**, which `FS::Local::*` then opens again by name.

Problems:

- **TOCTOU:** any process that can write in the workspace (a terminal, an
  LSP, a build script, a git hook, a plugin task) can swap a checked
  directory for a symlink between the check and the open.
- **Atomic write:** it opens a temp file next to the target by name, then
  renames. A parent directory swapped for a symlink in between redirects it.
- **NUL bytes and Windows path quirks** are not rejected explicitly. On
  Windows that means `:` alternate streams, reserved names, trailing dots
  and spaces, 8.3 names and case.
- **Same resolver elsewhere:** it also guards `lsp.*`, `dap.*` paths and the
  `term.start` cwd.
- **ACP agent:** its `fs/read_text_file` and `fs/write_text_file` delegates
  have no confinement (`src/Redactor/AgentHostAdapter.cpp`).

Without a race, the resolver holds: symlinks pointing out are resolved and
rejected, writes to a dangling link replace the link, and a NUL can only
shorten the path to one inside the workspace.

### 1.4 What the container gives

`cloud/Dockerfile`:

- A non-root user (uid 1000).
- `tini` as PID 1.
- One container per workspace.

It has **no** `cap_drop`, `no-new-privileges`, read-only root file system,
pids or memory limits, or egress policy (`cloud/docker-compose.yml`). The
terminal gives the token holder a full shell in the container, by design.

### 1.5 Defects found

1. **The token leaks to every child.** *(Checked.)* `REDACTOR_SERVER_TOKEN`
   is read with `getenv` and never removed. Terminals, git, tasks, LSP, DAP
   and the ACP agent all inherit it, so a language-server plugin or build
   script from a malicious repository can read it.
2. **Inherited sockets.** *(Checked.)* ixwebsocket creates the listening
   socket and accepted sockets without `SOCK_CLOEXEC`
   (`IXSocketServer.cpp`: `socket(...)` and `accept(...)`).
   - Only the terminal closes fds ≥ 3.
   - Git's `posix_spawn` (and tasks', and gh's) add no close actions.
   - So a git hook or `core.fsmonitor` program inherits the server's
     listening socket. It could `accept()` the next client's connection,
     with its `?token=`, or use live client sockets.
   - Windows `TaskHost` passes `bInheritHandles=TRUE`.
3. **Repository config runs code through git.** *(Checked: no
   `core.fsmonitor` override.)* `git status` honours `core.fsmonitor` from
   `.git/config`, and `git diff` honours diff drivers and textconv. The
   editor runs both on every refresh, without any user action.
4. **Plugin SQLite reaches outside the workspace.** *(Checked.)*
5. **TOCTOU in every workspace path check** (1.3).
6. **Pre-auth frames.** Fixed in #651 (server) and the ClaudeBridge
   follow-up. Kept as a regression test.

## 2. Threat model

**The token holder is the user.** In single-tenant cloud mode they own
everything in the container, including a shell. Protecting the container
from its own user is not a goal.

| Attacker | In scope? | What must hold |
|---|---|---|
| (a) Unauthenticated network client | Yes | No handler runs before Origin and token pass, pipelined frames included. The token is never in logs or child processes. No child can take over the listening socket. |
| (b) Malicious repository content: `.git/config`, `tsconfig` plugins and `node_modules`, `build.rs`, `.redactor/plugins/*/config.toml`, symlinks and odd names | Yes, **the main case** | Code that runs *because the user opened the repository* (LSP, git, DAP adapter, plugin tasks) cannot read outside the workspace and toolchains, and cannot read the token, `~/.ssh` or `~/.redactor`. It cannot write outside its allowed paths and has no network unless its profile allows it. Path tricks cannot make `fs.*` touch anything outside. |
| (c) Malicious or compromised plugin | Yes, at host-API level | No reads outside the workspace through host APIs. No spawns outside its consented allowlist, and what it does spawn is confined. **Out of scope:** a memory-safety escape from a VM (#15). |
| (d) One user against another | Yes, at deployment | A separate container (or uid) per user, enforced by the orchestrator. |
| The token holder | No | They have a shell. |
| Kernel or runtime escapes, side channels, a malicious `/usr` toolchain | No | Patch the host. |
| The ACP agent | Partly | See 5.6. |

## 3. Layers and who owns what

| Protection | Owner |
|---|---|
| Separation between users | Container or uid |
| Workspace-wide CPU, memory and pids caps | Container (cgroup v2) |
| Egress policy (block `169.254.169.254`, internal ranges) | Network policy around the container |
| Root, capabilities, setuid | Container (`cap_drop: ALL`, `no-new-privileges`, read-only root fs) |
| Auth, Origin, pre-auth frames | `RedactorServer` |
| Path confinement for every workspace file operation | `WorkspaceFs` (new) |
| Plugin host-API limits | `src/Ext/*` |
| Environment, fds, cwd, timeouts and profile for every child | Spawn broker (new, `src/Sandbox/`) |
| Filesystem, syscall and network rules for one child | The broker's launcher stage |

Rule: a layer may add restrictions, but none relies on a layer above it
alone. Example: `fs.*` stays confined even though a terminal exists.

## 4. In-process path confinement: `WorkspaceFs`

```
struct WorkspaceFs {            // Box<WorkspaceFs> in RedactorServer / ScriptHost
  OwnedFd root;                 // open(workspace, O_PATH|O_DIRECTORY|O_CLOEXEC), once
  Result<OwnedFd> OpenRead(std::string_view rel);
  Result<OwnedFd> OpenDir(std::string_view rel);
  Result<void>    WriteAtomic(std::string_view rel, Span data);
  Result<Stat>    StatNoFollow(std::string_view rel);
  Result<Entries> List(std::string_view rel);
};
```

**Linux 5.6 and later.** Every lookup is
`openat2(root, rel, RESOLVE_BENEATH | RESOLVE_NO_MAGICLINKS)`.

- The kernel rejects absolute paths, and any `..` or symlink that leaves the
  root. It checks each component atomically, so swapping in a symlink
  cannot win a race.
- Symlinks that stay inside the workspace keep working.
- `WriteAtomic`:
  1. Open the parent directory beneath root.
  2. `openat(parent, ".name.tmpN", O_CREAT|O_EXCL|O_NOFOLLOW, mode)`.
  3. Write, then `fsync`.
  4. `renameat` within the parent.
- `List` uses `fdopendir` on the opened directory fd.
- Reads and writes use the returned fd. A path string never leaves the type.

**Fallbacks.**

- **Linux without `openat2`, or an old Docker seccomp profile:** walk the
  components with `openat(dirfd, part, O_PATH|O_NOFOLLOW)` and **refuse any
  symlink**. That is stricter, but correct.
- **macOS:** the same walk, plus `O_NOFOLLOW_ANY` on the final open.
- **Windows:** keep the canonical check, reject reparse points, `:`,
  reserved names, trailing dots and spaces, and short names. Exposing
  `--serve` from Windows is documented as unsupported.

**Input rules on every platform, before any syscall.** Reject:

- embedded NUL;
- C0 control characters;
- paths longer than `PATH_MAX`.

`//` is normalized rather than rejected. An absolute path under the
workspace is accepted and made relative.

**No Unicode normalization.** The kernel does the containment, so
homoglyphs and fullwidth dots cannot escape.

**Not covered:** hard links that already exist inside the workspace, and
bind mounts (`RESOLVE_NO_XDEV` is optional).

## 5. Spawn broker and profiles

### 5.1 One entry point

```
struct SpawnSpec {
  Profile profile;     // TERMINAL, LSP, DAP, GIT_READ, GIT_WRITE, GIT_REMOTE, GH, PLUGIN_TASK, AGENT
  std::vector<std::string> argv; std::string cwd;
  EnvPolicy env;       // allowlist + additions; never REDACTOR_SERVER_TOKEN
  PluginGrant *grant;  // PLUGIN_TASK: the consented manifest rules
  Stdio stdio;
};
Result<LaunchPlan> Sandbox::Plan(const SpawnSpec &);
```

Each call site keeps its mechanism (SDL process, `posix_spawnp`, pty fork),
but takes its argv, env and cwd from `Sandbox::Plan`. The planned argv is
`[redactor, "--sandbox-exec", <profile>, "--", real argv...]`.

The launcher is a branch at the top of `main()`, before SDL starts. It runs
in a fresh single-threaded process, applies the profile, then `execve`s the
real program.

| Option | Pros | Cons |
|---|---|---|
| **Re-exec launcher (recommended)** | One implementation for all mechanisms. No async-signal-safety constraints. Testable alone. | One extra exec per spawn. |
| Confine inside fork | Saves an exec | Must not allocate after fork in a threaded process. Impossible through `SDL_CreateProcess` and `posix_spawn`. |

A CI test fails if `posix_spawn`, `fork`, `exec*`, `SDL_CreateProcess*`,
`CreateProcess*`, `popen` or `system` appear outside `src/Sandbox/`,
`Teletype_*` and `JsonRpc.cpp`, and those three must call `Sandbox::Plan`.

**Always done, every platform and profile (Phase 1):**

- **Environment allowlist:** `PATH LANG LC_* TERM HOME USER SHELL TMPDIR TZ`,
  plus additions per profile (for example `SSH_AUTH_SOCK` for `GIT_REMOTE`
  and terminals). Never the token. At startup the server reads the token
  and `unsetenv`s it while still single-threaded. `/proc/<pid>/environ`
  still shows the original value, so the docs recommend `--token-file`.
- **Close every fd above 2:** `close_range(3, ~0, 0)`, with a
  `/proc/self/fd` walk as fallback, or `closefrom`. On Windows,
  `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` with stdio only.
- **cwd** is opened through `WorkspaceFs` and passed as an fd (`fchdir`).
- **Limits:** `RLIMIT_CORE=0` and a bounded `RLIMIT_NOFILE`. No
  `RLIMIT_NPROC` (it counts per uid) and no `RLIMIT_AS` (it breaks JITs).
- **Process groups**, plus `pidfd` on Linux and a job object on Windows, so
  that Stop kills the whole tree.

### 5.2 Linux mechanisms

Launcher order:

1. Parse the profile.
2. `close_range`.
3. `fchdir`.
4. rlimits.
5. `PR_SET_NO_NEW_PRIVS`.
6. Landlock.
7. seccomp.
8. `execve`.

If a required step fails, the launcher exits 126 with a message.

**Landlock (the core filesystem mechanism).**

- Allowlist rules per path for read, write, execute, readdir, make, remove,
  refer and truncate.
- Unprivileged and inherited by every descendant.
- Since kernel 5.13, a confined process cannot ptrace, or read
  `/proc/<pid>/mem` and `environ` of processes outside its domain, which
  protects the server process.

| ABI | Kernel | What it adds |
|---|---|---|
| 1 | 5.13 | Basic rules. Cross-directory rename and link are always denied, which breaks git and npm. |
| 2 | 5.19 | `REFER`. Minimum for write profiles. |
| 3 | 6.2 | `TRUNCATE`. Recommended. |
| 6 | 6.12 | Scoping of abstract unix sockets and signals. |

- The LSM must be enabled at boot. Debian 13, Ubuntu 24.04 and Fedora do.
- Docker Engine 23 and later allows the syscalls in its default seccomp
  profile (verify on the target host).
- Landlock **cannot deny a subpath of an allowed path**. Profiles list what
  *is* allowed.

**seccomp-bpf: a denylist per profile, allowing everything else.** An
allowlist isn't maintainable for shells, node, clangd and build tools. The
filter checks the architecture and denies the x32 ABI.

Denied in every profile:

- `mount umount2 pivot_root chroot unshare setns`
- `bpf perf_event_open kexec_* init_module finit_module delete_module`
- `keyctl add_key request_key userfaultfd io_uring_setup`
- unsafe `personality` values
- `ioctl(TIOCSTI)` and `ioctl(TIOCLINUX)`
- `ptrace process_vm_readv process_vm_writev` (except in `DAP`)

No-network profiles also deny `socket()` for every family except
`AF_UNIX`.

**Namespaces: not in v1.**

- Docker's default seccomp profile only allows `unshare` and
  `clone(CLONE_NEWUSER)` with `CAP_SYS_ADMIN`.
- Ubuntu 23.10 and later restrict unprivileged user namespaces through
  AppArmor.
- They could become an extra layer later (Phase 4), never a requirement.

**cgroups v2:** caps for a whole workspace come from the container.
Per-child cgroups only where `/sys/fs/cgroup` is delegated (Phase 4).

### 5.3 Profiles

Key:

- **sys** = read-only `/usr /lib /lib64 /bin /sbin /etc /opt`, `/proc` read,
  `/dev/null /dev/urandom /dev/tty /dev/pts`.
- **ws** = the workspace.
- **scratch** = a private directory per spawn, set as the child's `HOME` and
  `TMPDIR`.
- **tc** = the configured toolchain directories.

| Profile | Read | Write | Execute | Network | ptrace | Notes |
|---|---|---|---|---|---|---|
| `TERMINAL` desktop | unconfined | unconfined | any | yes | yes | Env and fd hygiene only. |
| `TERMINAL` `--serve` | all but `~/.redactor`, the token file, the server's `/proc` | ws, `/tmp`, `$HOME` | any | yes (container egress policy) | own children | Phase 4, opt-in. |
| `LSP` | sys, ws, tc | `ws/.cache`, scratch | sys, tc, `ws/node_modules/.bin` | **no** | no | clangd writes `.cache/clangd`. |
| `DAP` | sys, ws, tc | ws, scratch | sys, tc, ws | AF_INET (debugpy uses localhost TCP) | **yes**, own descendants | A debuggee can reach the network. Documented. |
| `GIT_READ` (status, diff, log) | ws, git configs | `ws/.git` | git | no | no | `-c core.fsmonitor= -c core.hooksPath=/dev/null --no-ext-diff --no-textconv -c protocol.allow=never` |
| `GIT_WRITE` (stage, commit, checkout) | as above | ws | sys, ws (hooks) | no | no | Hooks run, confined. |
| `GIT_REMOTE` (fetch, pull, push) | + `~/.ssh`, credential helpers | ws | + helpers | yes | no | Only on an explicit user action. |
| `GH` | ws, `~/.config/gh`, sys | scratch | gh, git | yes | no | Only on a user action. |
| `PLUGIN_TASK` | sys, ws, tc ∩ manifest | manifest `write` paths, scratch | manifest commands | manifest `network` (default no) | no | Section 6. |
| `AGENT` (ACP) | desktop: unconfined; `--serve`: as `TERMINAL --serve` | | | yes | | 5.6 |

What breaks, and how the profiles allow for it:

- **Language servers** need toolchains outside `/usr` (`~/.cargo`,
  `~/.rustup`, `~/go`, `~/.nvm`, `~/.local`). They come from defaults per
  server plus `[sandbox] toolchains`. A denial shows a toast offering to
  allow the path.
- **Debuggers** need ptrace of their own child. Attaching to an unrelated
  PID is not supported.
- **Git** needs config and credentials. Credentials exist only in
  `GIT_REMOTE`.

### 5.4 Configuration (user config only, never the workspace)

```toml
[sandbox]
mode = "auto"            # off | auto | required; --serve defaults to required
toolchains = ["~/.cargo", "~/.rustup", "~/go", "~/.nvm"]
[sandbox.lsp.rust-analyzer]
read = ["~/.cargo/registry"]
network = false
```

### 5.5 Defaults

| | Linux desktop | Linux `--serve` | macOS | Windows |
|---|---|---|---|---|
| WorkspaceFs, env and fd hygiene, git hardening, sqlite limits | on | on | on | on |
| `PLUGIN_TASK` profile | on (refused if Landlock is missing) | required | Seatbelt | job object + AppContainer (opt-in) |
| `LSP`, `GIT_*`, `DAP` profiles | opt-in for one release, then on in `auto` | required (refuse to start on Landlock ABI < 2 unless `--sandbox=best-effort`) | opt-in (no DAP) | job object only |
| `TERMINAL` profile | never | opt-in | never | job object only |

### 5.6 The ACP agent

Claude Code and similar agents need network, their own config and the
user's toolchain.

- **Desktop:** unconfined, hygiene only.
- **`--serve`:** the `TERMINAL --serve` profile.
- **Either way:** its file delegates go through `WorkspaceFs` in `--serve`.

### 5.7 macOS (Seatbelt)

The launcher calls `sandbox_init_with_parameters` with an SBPL profile
generated from the same table.

- **Pros:** it can deny a subpath inside an allowed one, unlike Landlock.
- **Limits:** the API is deprecated and SBPL is undocumented (Chrome and
  Bazel still rely on it). There is no debugging under it (`debugserver`
  needs `task_for_pid`).

Recommendation: `PLUGIN_TASK` on, `LSP` and `GIT_*` opt-in, terminals and
DAP unconfined.

### 5.8 Windows

**A job object for every spawn:**

- kill-on-close;
- a process limit for tasks;
- a memory limit;
- UI restrictions.

The launcher assigns itself to the job, so the existing `CreateProcess`
calls need no change.

**A job object does not restrict the filesystem, the network or the
registry.**

- Low integrity stops writes but not reads.
- **AppContainer** is the real option. It denies by default and gets ACEs on
  the workspace and toolchains; without `internetClient` it has no network.
- The cost of AppContainer: it **adds a persistent ACE to the user's
  workspace directory**.

Recommendation: AppContainer for `PLUGIN_TASK` only, opt-in.

### 5.9 RAII types (AGENTS.md: no std smart pointers)

`Owned<T, Free, Null>` in `src/Basics/Owned.hpp` covers most of these:

| Type | Definition |
|---|---|
| `OwnedFd` | `Owned<int, CloseFd, -1>` |
| `WorkspaceFs` | in a `Box<>`, owns `OwnedFd root` |
| `ChildProcess` | pid + pidfd; its destructor kills the group and reaps |
| `ScratchDir` | removes the tree in its destructor |
| `JobHandle` | `Owned<HANDLE, CloseHandle, nullptr>` |
| `OwnedSid` | `Owned<PSID, FreeSid, nullptr>` |
| `ProcThreadAttrList` | owns a `Box<U8[]>` buffer; its destructor calls `DeleteProcThreadAttributeList` |
| `SandboxError` | `Owned<char *, sandbox_free_error, nullptr>` |

## 6. Plugins

Plugin code runs in the editor process. Every guarantee here is about the
**host functions** a plugin can call and the **processes** it can start.

**Host-API fixes (Phase 1):**

- **SQLite:** relative paths under the plugin's storage directory through
  `WorkspaceFs`, plus `:memory:`. `SQLITE_LIMIT_ATTACHED = 0`. Extension
  loading stays off.
- **Storage and config:** move them out of the workspace (D9).
- **`files`:** `ReadProjectText` goes through `WorkspaceFs`. `OpenFolder`
  asks the user first.
- **Trusted plugins** still skip the prompt, but obey allowlists and
  profiles like the rest.

**Manifest extension.** A bare `"tasks"` still parses, shown as "any
command" with a strong warning, and is refused in `--serve`.

```toml
permissions = ["tasks", "files"]
[permissions.tasks]
commands = [
  { program = "cargo", args = ["check", "--message-format=json", "*"] },
  { program = "rg" },
]
write   = ["target/"]
network = false
```

From consent to OS rules:

1. **At consent time:** each program is resolved to an absolute path. The
   prompt shows the programs, write paths and network. The grant is stored
   per (plugin, version, manifest hash), so a manifest change asks again.
2. **On each task:** `TaskHost` matches command and arguments against the
   grant (`*` only as the last element). No match means refused, with
   nothing spawned.
3. **Spawn:** the `PLUGIN_TASK` profile, built from the grant.

`cargo check` still runs repository code (`build.rs`). The allowlist limits
*what plugins choose to run*; the OS profile limits *what that code can
reach*.

## 7. Terminals

A terminal is the user's shell.

- **Desktop:** hygiene only (no token, no inherited fds).
- **Cloud:** the container is the confinement. An optional Landlock profile
  hides `~/.redactor` and the token file, and limits writes to the
  workspace, `/tmp` and `$HOME`. A real workspace-only view needs a mount
  namespace (D9b).

## 8. Rollout

**Phase 0: pre-auth frames (done: #651 and the ClaudeBridge follow-up).**
Pipelined frames with a bad token or Origin run no handler.

**Phase 1: hygiene and correct confinement, no kernel features, all
platforms, on by default.**

1. `WorkspaceFs` for `fs.*`, `lsp.open`, `dap.*` paths, the `term.start`
   cwd, plugin `files` and storage, and the ACP delegates in `--serve`.
2. `Sandbox::Plan`: environment allowlist, close fds, cwd as fd, process
   groups, `unsetenv` of the token.
3. Git hardening flags on background calls.
4. SQLite limits and the `TaskHost` commands allowlist.
5. A CI check that bans raw spawns.

Phase 1 acceptance:

- The path suite through RPC and the plugin API: `../`, absolute paths,
  `%2e%2e`, NUL, overlong paths, symlinks to `/etc/passwd`, a symlinked
  directory, absolute symlinks, a **symlink swap race** (10⁶ flips while
  reading), fullwidth and homoglyph dots, and NFC/NFD names. Nothing outside
  the workspace may be read or written.
- `ls /proc/self/fd` from a task, a git hook and an LSP shows only 0-2. The
  token is absent from their environment.
- A repository with `core.fsmonitor=./evil` leaves no marker after
  `git.status` and `git.diff`.
- Plugin `sqlite.open("/tmp/x.db")` and `ATTACH` are refused.
- A command outside a plugin's grant is refused with no `execve`.

**Phase 2: the Linux launcher, with Landlock and seccomp.** A
malicious-repository fixture (a tsserver plugin, `build.rs`, a git hook)
tries to:

- read `~/.ssh`, the lockfiles and `/proc/<server>/environ`;
- write `~/.bashrc`;
- connect over TCP and UDP;
- ptrace the server;
- use `TIOCSTI`, `unshare` and `io_uring`.

All of it must be denied, under Docker's default seccomp profile and on
bare metal.

**Phase 3: Windows and macOS.** Job objects everywhere, AppContainer and
Seatbelt for `PLUGIN_TASK`.

**Phase 4: deployment.**

- Compose hardening: `cap_drop: ALL`, `no-new-privileges`, read-only root,
  `pids_limit`, `mem_limit`, and an egress policy.
- One container per user.
- Optional terminal profile and namespaces.

**Phase 5 (separate design):** the out-of-process plugin host (#15).

## 9. Decisions

| # | Decision | Recommendation |
|---|---|---|
| D1 | Multi-user model | One container per user. No multi-tenancy in one process. |
| D2 | Confinement mechanism | Re-exec launcher. |
| D3 | `--serve` without Landlock ABI ≥ 2 | Refuse to start; `--sandbox=best-effort` overrides. |
| D4 | Desktop defaults | `PLUGIN_TASK` on. `LSP`, `GIT_*`, `DAP` opt-in for one release, then on in `auto`. |
| D5 | Symlinks in `fs.*` | Follow when they stay beneath the workspace (openat2); refuse all in the fallback. |
| D6 | Terminal in `--serve` | The container is the box. The Landlock profile is opt-in. |
| D7 | ACP agent | Unconfined on the desktop; `TERMINAL --serve` profile in the cloud; file delegates through `WorkspaceFs` in `--serve`. |
| D8 | Windows AppContainer (ACEs on the workspace) | Opt-in, plugin tasks only. |
| D9 | Plugin storage and config in `.redactor/plugins/` | Move to `~/.redactor/plugin-data/<ws-hash>/`, with migration. |
| D9b | Namespaces | Not in v1. |
| D10 | Trusted bundled plugins | Keep no-prompt, bound by allowlists and profiles. |
| D11 | Bare `"tasks"` | Allowed on the desktop with a warning; refused in `--serve`. |
| D12 | Git hooks on commit | Run under `GIT_WRITE` (confined), not disabled. |
| D13 | Network for LSPs | Off by default, with an override per server. |
| D14 | Out-of-process plugin host | A separate project. Fuzz the host bindings meanwhile. |
