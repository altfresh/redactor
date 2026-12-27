#include "GitService.hpp"
#include "Basics/SpawnHygiene.hpp"
#include "Basics/PosixSpawnShim.hpp"
#include "Services/RemoteClient.hpp"
#include "LSP/JsonWriter.hpp"
#include "cJSON.h"
#include "Doctor/Doctor.hpp"
#include "Basics/Owned.hpp"
#include <atomic>
#include <sstream>
#include <filesystem>

#if defined(_WIN32)
#include <SDL3/SDL.h>
#elif !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

// Runs `git -C <repo_root> <args...>` directly, with no shell in between, so
// paths, refs and commit messages are plain arguments: nothing gets expanded,
// split or unquoted on the way. Returns true when git exited with status 0;
// `out`, if given, receives stdout whatever the exit status (`git diff
// --no-index` exits 1 when the files differ, with the diff on stdout).
static bool RunGit(std::string_view repo_root, const std::vector<std::string> &args, std::string *out, bool capture_stderr = false)
{
#if defined(__EMSCRIPTEN__)
  (void)repo_root; (void)args; (void)out; (void)capture_stderr;
  return false;
#else
  // A repository's own config must not make the editor's git run programs.
  // The editor runs status and diff on every refresh, with no action of the
  // user's, and a .git/config that came with the folder (an uploaded or
  // shared workspace, not a clone) can name one: core.fsmonitor runs on
  // every status; an external diff driver or a textconv filter on every
  // diff, show, log -p or blame. fsmonitor only makes status faster.
  std::vector<std::string> full = {"git", "-C", std::string(repo_root), "-c", "core.fsmonitor=false"};
  full.insert(full.end(), args.begin(), args.end());
  if (!args.empty() && (args[0] == "diff" || args[0] == "show" || args[0] == "log")) {
    full.insert(full.begin() + 6, {"--no-ext-diff", "--no-textconv"});
  } else if (!args.empty() && args[0] == "blame") {
    full.insert(full.begin() + 6, "--no-textconv");
  }

  std::vector<char *> argv;
  for (std::string &arg : full) argv.push_back(arg.data());
  argv.push_back(nullptr);

#if defined(_WIN32)
  Owned<SDL_PropertiesID, SDL_DestroyProperties, 0> props(SDL_CreateProperties());
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, out ? SDL_PROCESS_STDIO_APP : SDL_PROCESS_STDIO_NULL);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, (out && capture_stderr) ? SDL_PROCESS_STDIO_APP : SDL_PROCESS_STDIO_NULL);
  Owned<SDL_Process *, SDL_DestroyProcess> proc(SDL_CreateProcessWithProperties(props));
  if (!proc) return false;

  if (out) {
    size_t size = 0;
    Owned<void *, SDL_free> data(SDL_ReadProcess(proc, &size, nullptr));
    if (data) {
      out->assign((const char *)data.get(), size);
    }
  }
  int exit_code = -1;
  SDL_WaitProcess(proc, true, &exit_code);
  return exit_code == 0;
#else
  // posix_spawnp rather than SDL_CreateProcess: SDL's POSIX backend walks
  // every fd up to the open-file limit to close them in the child, and on
  // macOS (no /proc/self/fd to enumerate) that costs ~230 ms per spawn with
  // a 1M limit — far too slow for calls made on the UI thread.
  //
  // The pipe is close-on-exec: a process another thread spawns meanwhile (a
  // language server) would otherwise inherit its write end, and the read below
  // would wait for that process to exit. dup2 onto git's stdout clears the
  // flag for git itself.
  int pipe_fds[2] = {-1, -1};
#ifdef __APPLE__
  // No pipe2; the window between pipe and fcntl is left open.
  if (out && pipe(pipe_fds) != 0) return false;
  if (out) {
    fcntl(pipe_fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(pipe_fds[1], F_SETFD, FD_CLOEXEC);
  }
#else
  if (out && pipe2(pipe_fds, O_CLOEXEC) != 0) return false;
#endif

  // The child gets its own copy of the environment. setenv would rewrite the
  // process's `environ` while git jobs on other threads are reading it to spawn.
  std::vector<std::string> env_strings;
  for (char **e = environ; *e; e++) {
    if (std::string_view(*e).starts_with("GIT_TERMINAL_PROMPT=")) continue;
    env_strings.emplace_back(*e);
  }
  env_strings.push_back("GIT_TERMINAL_PROMPT=0");
  std::vector<char *> envp;
  for (std::string &s : env_strings) envp.push_back(s.data());
  envp.push_back(nullptr);

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  if (out) {
    posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
    if (capture_stderr) {
      posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDERR_FILENO);
    } else {
      posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    }
    posix_spawn_file_actions_addclose(&actions, pipe_fds[0]);
    posix_spawn_file_actions_addclose(&actions, pipe_fds[1]);
  } else {
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
  }
  // Git runs hooks and repository-configured programs: none of them gets
  // the editor's sockets or files.
  if (!AddCloseInheritedFds(&actions)) {
    posix_spawn_file_actions_destroy(&actions);
    if (out) { close(pipe_fds[0]); close(pipe_fds[1]); }
    return false;
  }

  pid_t pid = -1;
  int spawn_result = posix_spawnp(&pid, "git", &actions, nullptr, argv.data(), envp.data());
  posix_spawn_file_actions_destroy(&actions);

  if (out) close(pipe_fds[1]);
  if (spawn_result != 0) {
    if (out) close(pipe_fds[0]);
    return false;
  }

  if (out) {
    char buffer[4096];
    while (true) {
      ssize_t n = read(pipe_fds[0], buffer, sizeof(buffer));
      if (n > 0) {
        out->append(buffer, (size_t)n);
      } else if (n < 0 && errno == EINTR) {
        continue;
      } else {
        break;
      }
    }
    close(pipe_fds[0]);
  }

  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) return false;
  }
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
#endif
}

static std::string RunGitCmd(std::string_view repo_root, const std::vector<std::string> &args)
{
  std::string out;
  RunGit(repo_root, args, &out);
  return out;
}

static bool RunGitAction(std::string_view repo_root, const std::vector<std::string> &args)
{
  return RunGit(repo_root, args, nullptr);
}

// Refs, hashes and branch names are passed before any `--`, so one starting
// with '-' would be parsed by git as an option instead of a name.
static bool IsPlainRevArg(std::string_view arg)
{
  return !arg.empty() && arg[0] != '-';
}

// Set on the main thread, read by job-pool tasks (the git status poll, git
// views' fetches). Each reader loads it once and uses what it loaded, so a
// clear meanwhile can't turn a checked pointer into a null one. Clearing
// doesn't wait for readers: whoever frees the client must first stop the
// threads that may still hold it (~RedactorApp stops its job pool first).
static std::atomic<RemoteClient *> g_remote_git_client{nullptr};

void GitService::SetRemoteClient(RemoteClient *client)
{
  g_remote_git_client.store(client, std::memory_order_release);
}

auto GitService::GetRemoteClient() -> RemoteClient *
{
  return g_remote_git_client.load(std::memory_order_acquire);
}

static GitFileStatus::State ParseGitState(const std::string &st)
{
  if (st == "unmodified") return GitFileStatus::State::UNMODIFIED;
  if (st == "modified")   return GitFileStatus::State::MODIFIED;
  if (st == "staged")     return GitFileStatus::State::STAGED;
  if (st == "untracked")  return GitFileStatus::State::UNTRACKED;
  if (st == "deleted")    return GitFileStatus::State::DELETED;
  if (st == "renamed")    return GitFileStatus::State::RENAMED;
  if (st == "conflicted") return GitFileStatus::State::CONFLICTED;
  if (st == "ignored")    return GitFileStatus::State::IGNORED;
  return GitFileStatus::State::UNMODIFIED;
}

auto GitService::Local::DetectRepo(std::string_view search_path) -> std::optional<std::string>
{
  if (search_path.empty()) return std::nullopt;
  std::string out = RunGitCmd(search_path, {"rev-parse", "--show-toplevel"});
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
    out.pop_back();
  }
  if (!out.empty() && std::filesystem::is_directory(out)) {
    return out;
  }
  return std::nullopt;
}

auto GitService::DetectRepo(std::string_view search_path) -> std::optional<std::string>
{
  if (RemoteClient *remote = GetRemoteClient()) {
    auto status_json = remote->GitStatus();
    if (!status_json) return std::nullopt;
    JsonDocument parsed(cJSON_Parse(status_json->c_str()));
    cJSON *doc = parsed.root;
    if (!doc) return std::nullopt;
    cJSON *rr = cJSON_GetObjectItem(doc, "repoRoot");
    std::string root = (rr && rr->valuestring) ? rr->valuestring : "";
    return root.empty() ? std::nullopt : std::optional<std::string>(root);
  }
  return Local::DetectRepo(search_path);
}

auto GitService::Local::GetStatus(std::string_view repo_root) -> std::vector<GitFileStatus>
{
  std::vector<GitFileStatus> result;
  std::string raw = RunGitCmd(repo_root, {"status", "--porcelain", "--ignored"});
  std::istringstream stream(raw);
  std::string line;

  while (std::getline(stream, line)) {
    if (line.size() < 4) continue;
    char staged_code = line[0];
    char unstaged_code = line[1];
    std::string path = line.substr(3);

    if (staged_code == '!' && unstaged_code == '!') {
      GitFileStatus st;
      st.path = path;
      if (!st.path.empty() && st.path.back() == '/') {
        st.path.pop_back(); // Remove trailing slash for directories
      }
      st.state = GitFileStatus::State::IGNORED;
      result.push_back(st);
      continue;
    }

    // Unmerged (conflicted) entries: both columns come from the "us"/"them"
    // alphabet (U/A/D) rather than the usual index/worktree split, e.g. "UU"
    // (both modified), "AA" (both added), "DD" (both deleted), or one side
    // unchanged ("AU", "UA", "DU", "UD"). Report these as a single
    // CONFLICTED entry instead of running them through the staged/unstaged
    // split below, which would otherwise read them as a plain modification.
    static const std::pair<char, char> conflict_codes[] = {
      {'U', 'U'}, {'A', 'A'}, {'D', 'D'}, {'A', 'U'}, {'U', 'A'}, {'D', 'U'}, {'U', 'D'}
    };
    bool is_conflict = false;
    for (auto &[a, b] : conflict_codes) {
      if (staged_code == a && unstaged_code == b) { is_conflict = true; break; }
    }
    if (is_conflict) {
      GitFileStatus st;
      st.path = path;
      st.is_staged = false;
      st.state = GitFileStatus::State::CONFLICTED;
      result.push_back(st);
      continue;
    }

    // Staged status
    if (staged_code != ' ' && staged_code != '?' && staged_code != '!') {
      GitFileStatus st;
      st.path = path;
      st.is_staged = true;
      if (staged_code == 'A') st.state = GitFileStatus::State::STAGED;
      else if (staged_code == 'M') st.state = GitFileStatus::State::MODIFIED;
      else if (staged_code == 'D') st.state = GitFileStatus::State::DELETED;
      else if (staged_code == 'R') st.state = GitFileStatus::State::RENAMED;
      else st.state = GitFileStatus::State::MODIFIED;
      result.push_back(st);
    }

    // Working directory status
    if (unstaged_code != ' ' && unstaged_code != '\0') {
      GitFileStatus st;
      st.path = path;
      st.is_staged = false;
      if (unstaged_code == '?') st.state = GitFileStatus::State::UNTRACKED;
      else if (unstaged_code == 'M') st.state = GitFileStatus::State::MODIFIED;
      else if (unstaged_code == 'D') st.state = GitFileStatus::State::DELETED;
      else st.state = GitFileStatus::State::MODIFIED;
      result.push_back(st);
    }
  }

  return result;
}

auto GitService::GetStatus(std::string_view repo_root) -> std::vector<GitFileStatus>
{
  if (RemoteClient *remote = GetRemoteClient()) {
    std::vector<GitFileStatus> result;
    auto status_json = remote->GitStatus();
    if (!status_json) return result;
    JsonDocument parsed(cJSON_Parse(status_json->c_str()));
    cJSON *doc = parsed.root;
    if (!doc) return result;
    cJSON *files = cJSON_GetObjectItem(doc, "files");
    if (files && cJSON_IsArray(files)) {
      int count = cJSON_GetArraySize(files);
      for (int i = 0; i < count; i++) {
        cJSON *item = cJSON_GetArrayItem(files, i);
        cJSON *p = cJSON_GetObjectItem(item, "path");
        cJSON *s = cJSON_GetObjectItem(item, "state");
        cJSON *st = cJSON_GetObjectItem(item, "staged");
        result.push_back(GitFileStatus{
          .path = (p && p->valuestring) ? p->valuestring : "",
          .state = s ? ParseGitState(s->valuestring ? s->valuestring : "") : GitFileStatus::State::UNMODIFIED,
          .is_staged = st ? (bool)cJSON_IsTrue(st) : false
        });
      }
    }
    return result;
  }
  return Local::GetStatus(repo_root);
}

// Shared by GetCommits/GetFileHistory — both use the same "%H|%h|%an|%ar|%s"
// --pretty=format, just with a different `git log` filter in front.
static std::vector<GitCommitInfo> ParseCommitLog(const std::string &raw)
{
  std::vector<GitCommitInfo> commits;
  std::istringstream stream(raw);
  std::string line;

  while (std::getline(stream, line)) {
    if (line.empty()) continue;
    std::vector<std::string> parts;
    size_t start = 0;
    while (start < line.size()) {
      size_t bar = line.find('|', start);
      if (bar == std::string::npos) {
        parts.push_back(line.substr(start));
        break;
      }
      parts.push_back(line.substr(start, bar - start));
      start = bar + 1;
    }

    if (parts.size() >= 5) {
      commits.push_back({
        .hash = parts[0],
        .short_hash = parts[1],
        .author = parts[2],
        .date = parts[3],
        .summary = parts[4]
      });
    }
  }

  return commits;
}

auto GitService::Local::GetCommits(std::string_view repo_root, int max_count, std::string_view ref) -> std::vector<GitCommitInfo>
{
  std::vector<std::string> args = {"log", "-n", std::to_string(max_count), "--pretty=format:%H|%h|%an|%ar|%s"};
  if (!ref.empty()) {
    if (!IsPlainRevArg(ref)) return {};
    args.push_back(std::string(ref));
    args.push_back("--");
  }
  return ParseCommitLog(RunGitCmd(repo_root, args));
}

auto GitService::GetCommits(std::string_view repo_root, int max_count, std::string_view ref) -> std::vector<GitCommitInfo>
{
  if (RemoteClient *remote = GetRemoteClient()) {
    auto res = remote->GitCommits(max_count);
    return res ? *res : std::vector<GitCommitInfo>{};
  }
  return Local::GetCommits(repo_root, max_count, ref);
}

auto GitService::GetFileHistory(std::string_view repo_root, std::string_view rel_path, int max_count) -> std::vector<GitCommitInfo>
{
  std::string raw = RunGitCmd(repo_root, {"log", "--follow", "-n", std::to_string(max_count),
    "--pretty=format:%H|%h|%an|%ar|%s", "--", std::string(rel_path)});
  return ParseCommitLog(raw);
}

auto GitService::Local::GetCommitDiff(std::string_view repo_root, std::string_view hash) -> std::string
{
  if (!IsPlainRevArg(hash)) return "";
  return RunGitCmd(repo_root, {"show", std::string(hash)});
}

auto GitService::GetCommitFileDiff(std::string_view repo_root, std::string_view hash, std::string_view rel_path) -> std::string
{
  if (!IsPlainRevArg(hash)) return "";
  return RunGitCmd(repo_root, {"show", std::string(hash), "--", std::string(rel_path)});
}

auto GitService::GetBlame(std::string_view repo_root, std::string_view rel_path) -> std::vector<GitBlameLine>
{
  std::vector<GitBlameLine> result;
  std::string raw = RunGitCmd(repo_root, {"blame", "--line-porcelain", "--", std::string(rel_path)});
  std::istringstream stream(raw);
  std::string line;

  GitBlameLine current;
  bool have_header = false;

  while (std::getline(stream, line)) {
    if (!line.empty() && line[0] == '\t') {
      if (have_header) {
        result.push_back(current);
      }
      current = {};
      have_header = false;
      continue;
    }

    if (!have_header) {
      std::istringstream hs(line);
      std::string hash_tok;
      hs >> hash_tok;
      if (hash_tok.size() == 40) {
        current.hash = hash_tok;
        current.short_hash = hash_tok.substr(0, 7);
        current.uncommitted = (hash_tok.find_first_not_of('0') == std::string::npos);
        have_header = true;
      }
    } else if (line.rfind("author ", 0) == 0) {
      current.author = line.substr(7);
    } else if (line.rfind("summary ", 0) == 0) {
      current.summary = line.substr(8);
    }
  }

  return result;
}

auto GitService::Local::GetBranches(std::string_view repo_root, std::string &current_branch) -> std::vector<std::string>
{
  std::vector<std::string> branches;
  std::string raw = RunGitCmd(repo_root, {"branch", "--no-color"});
  std::istringstream stream(raw);
  std::string line;

  while (std::getline(stream, line)) {
    if (line.empty()) continue;
    bool is_current = (line[0] == '*');
    std::string bname = line.substr(2);
    while (!bname.empty() && (bname.back() == '\r' || bname.back() == ' ')) bname.pop_back();
    if (!bname.empty()) {
      branches.push_back(bname);
      if (is_current) {
        current_branch = bname;
      }
    }
  }

  return branches;
}

auto GitService::GetBranches(std::string_view repo_root, std::string &current_branch) -> std::vector<std::string>
{
  if (RemoteClient *remote = GetRemoteClient()) {
    auto res = remote->GitBranches(current_branch);
    return res ? *res : std::vector<std::string>{};
  }
  return Local::GetBranches(repo_root, current_branch);
}

auto GitService::Local::StageFile(std::string_view repo_root, std::string_view rel_path) -> bool
{
  return RunGitAction(repo_root, {"add", "--", std::string(rel_path)});
}

auto GitService::StageFile(std::string_view repo_root, std::string_view rel_path) -> bool
{
  if (RemoteClient *remote = GetRemoteClient()) return remote->GitStage(std::string(rel_path));
  return Local::StageFile(repo_root, rel_path);
}

auto GitService::Local::UnstageFile(std::string_view repo_root, std::string_view rel_path) -> bool
{
  return RunGitAction(repo_root, {"restore", "--staged", "--", std::string(rel_path)});
}

auto GitService::UnstageFile(std::string_view repo_root, std::string_view rel_path) -> bool
{
  if (RemoteClient *remote = GetRemoteClient()) return remote->GitUnstage(std::string(rel_path));
  return Local::UnstageFile(repo_root, rel_path);
}

auto GitService::Local::StageAll(std::string_view repo_root) -> bool
{
  return RunGitAction(repo_root, {"add", "-A"});
}

auto GitService::StageAll(std::string_view repo_root) -> bool
{
  if (RemoteClient *remote = GetRemoteClient()) return remote->GitStageAll();
  return Local::StageAll(repo_root);
}

auto GitService::Local::Commit(std::string_view repo_root, std::string_view message) -> bool
{
  return RunGitAction(repo_root, {"commit", "-m", std::string(message)});
}

auto GitService::Commit(std::string_view repo_root, std::string_view message) -> bool
{
  if (RemoteClient *remote = GetRemoteClient()) return remote->GitCommit(std::string(message));
  return Local::Commit(repo_root, message);
}

auto GitService::Local::SwitchBranch(std::string_view repo_root, std::string_view branch_name) -> bool
{
  if (!IsPlainRevArg(branch_name)) return false;
  return RunGitAction(repo_root, {"switch", std::string(branch_name)});
}

auto GitService::SwitchBranch(std::string_view repo_root, std::string_view branch_name) -> bool
{
  if (RemoteClient *remote = GetRemoteClient()) return remote->GitSwitchBranch(std::string(branch_name));
  return Local::SwitchBranch(repo_root, branch_name);
}

auto GitService::Local::CreateBranch(std::string_view repo_root, std::string_view branch_name) -> bool
{
  if (!IsPlainRevArg(branch_name)) return false;
  return RunGitAction(repo_root, {"branch", std::string(branch_name)});
}

auto GitService::CreateBranch(std::string_view repo_root, std::string_view branch_name) -> bool
{
  return Local::CreateBranch(repo_root, branch_name);
}

auto GitService::GetCommitDiff(std::string_view repo_root, std::string_view hash) -> std::string
{
  return Local::GetCommitDiff(repo_root, hash);
}

auto GitService::Local::GetFileDiff(std::string_view repo_root, std::string_view rel_path, bool staged) -> std::string
{
  std::vector<std::string> args = {"diff"};
  if (staged) args.push_back("--staged");
  args.push_back("--");
  args.push_back(std::string(rel_path));
  std::string out = RunGitCmd(repo_root, args);
  if (out.empty() && !staged) {
    out = RunGitCmd(repo_root, {"diff", "--no-index", "--", "/dev/null", std::string(rel_path)});
  }
  return out;
}

auto GitService::GetFileDiff(std::string_view repo_root, std::string_view rel_path, bool staged) -> std::string
{
  if (RemoteClient *remote = GetRemoteClient()) {
    auto res = remote->GitDiff(std::string(rel_path), staged);
    return res ? *res : "";
  }
  return Local::GetFileDiff(repo_root, rel_path, staged);
}

auto GitService::RevertFile(std::string_view repo_root, std::string_view rel_path) -> bool
{
  // First attempt: checkout from HEAD (discards both staged and unstaged changes for tracked files)
  bool ok = RunGitAction(repo_root, {"checkout", "HEAD", "--", std::string(rel_path)});
  if (!ok) {
    // Fallback: checkout -- without HEAD (useful if initial commit has not been made yet)
    ok = RunGitAction(repo_root, {"checkout", "--", std::string(rel_path)});
  }
  if (!ok) {
    // Untracked file: clean it. Git refuses paths outside the repo, so this can't
    // touch another file; a failed revert just reports the error.
    ok = RunGitAction(repo_root, {"clean", "-f", "--", std::string(rel_path)});
  }
  return ok;
}

auto GitService::GetFileAtHead(std::string_view repo_root, std::string_view rel_path) -> std::string
{
  // "<rev>:<path>" is git's own syntax and always uses '/', even on Windows.
  std::string spec = "HEAD:" + std::filesystem::path(rel_path).generic_string();
  return RunGitCmd(repo_root, {"show", spec});
}

auto GitService::GetChangedPaths(std::string_view repo_root) -> std::vector<std::string>
{
  std::vector<std::string> paths;
  if (GetRemoteClient()) return paths;
  // -z: paths as they are (no quoting), each entry ending in NUL; a rename or
  // copy is followed by its original path as one more entry.
  std::string raw = RunGitCmd(repo_root, {"status", "--porcelain=v1", "-z", "--untracked-files=all"});
  for (size_t start = 0; start < raw.size();) {
    size_t end = raw.find('\0', start);
    if (end == std::string::npos) end = raw.size();
    std::string_view entry(raw.data() + start, end - start);
    start = end + 1;
    if (entry.size() < 4) continue;
    paths.emplace_back(entry.substr(3));
    if (entry[0] == 'R' || entry[0] == 'C') {
      end = raw.find('\0', start);
      if (end == std::string::npos) end = raw.size();
      if (end > start) paths.emplace_back(raw.substr(start, end - start));
      start = end + 1;
    }
  }
  return paths;
}

auto GitService::GetCommittedFile(std::string_view repo_root, std::string_view rel_path) -> std::optional<std::string>
{
  if (GetRemoteClient()) return std::nullopt;
  std::string out;
  if (!RunGit(repo_root, {"show", "HEAD:" + std::filesystem::path(rel_path).generic_string()}, &out)) return std::nullopt;
  return out;
}

auto GitService::Local::GetAheadBehind(std::string_view repo_root) -> GitAheadBehind
{
  GitAheadBehind ab;
  std::string upstream = RunGitCmd(repo_root, {"rev-parse", "--abbrev-ref", "--symbolic-full-name", "@{u}"});
  while (!upstream.empty() && (upstream.back() == '\n' || upstream.back() == '\r')) {
    upstream.pop_back();
  }
  if (!upstream.empty()) {
    ab.has_upstream = true;
    ab.upstream_branch = upstream;
    std::string counts = RunGitCmd(repo_root, {"rev-list", "--left-right", "--count", "HEAD...@{u}"});
    std::istringstream iss(counts);
    iss >> ab.ahead >> ab.behind;
  }
  return ab;
}

auto GitService::GetAheadBehind(std::string_view repo_root) -> GitAheadBehind
{
  return Local::GetAheadBehind(repo_root);
}

auto GitService::Local::GetStashes(std::string_view repo_root) -> std::vector<GitStashEntry>
{
  std::vector<GitStashEntry> stashes;
  std::string raw = RunGitCmd(repo_root, {"stash", "list", "--format=%gd%x09%gs%x09%cr"});
  std::istringstream stream(raw);
  std::string line;
  while (std::getline(stream, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.empty()) continue;
    size_t tab1 = line.find('\t');
    if (tab1 == std::string::npos) continue;
    size_t tab2 = line.find('\t', tab1 + 1);
    GitStashEntry entry;
    entry.index_str = line.substr(0, tab1);
    if (tab2 != std::string::npos) {
      entry.message = line.substr(tab1 + 1, tab2 - tab1 - 1);
      entry.date = line.substr(tab2 + 1);
    } else {
      entry.message = line.substr(tab1 + 1);
    }
    stashes.push_back(std::move(entry));
  }
  return stashes;
}

auto GitService::GetStashes(std::string_view repo_root) -> std::vector<GitStashEntry>
{
  return Local::GetStashes(repo_root);
}

auto GitService::Local::Stash(std::string_view repo_root, std::string_view message) -> std::pair<bool, std::string>
{
  std::vector<std::string> args = {"stash", "push"};
  if (!message.empty()) {
    args.push_back("-m");
    args.push_back(std::string(message));
  }
  std::string out;
  bool ok = RunGit(repo_root, args, &out, true);
  return {ok, out};
}

auto GitService::Stash(std::string_view repo_root, std::string_view message) -> std::pair<bool, std::string>
{
  return Local::Stash(repo_root, message);
}

auto GitService::Local::StashPop(std::string_view repo_root, std::string_view stash_ref) -> std::pair<bool, std::string>
{
  std::vector<std::string> args = {"stash", "pop"};
  if (!stash_ref.empty()) {
    args.push_back(std::string(stash_ref));
  }
  std::string out;
  bool ok = RunGit(repo_root, args, &out, true);
  return {ok, out};
}

auto GitService::StashPop(std::string_view repo_root, std::string_view stash_ref) -> std::pair<bool, std::string>
{
  return Local::StashPop(repo_root, stash_ref);
}

auto GitService::Local::StashDrop(std::string_view repo_root, std::string_view stash_ref) -> std::pair<bool, std::string>
{
  std::vector<std::string> args = {"stash", "drop"};
  if (!stash_ref.empty()) {
    args.push_back(std::string(stash_ref));
  }
  std::string out;
  bool ok = RunGit(repo_root, args, &out, true);
  return {ok, out};
}

auto GitService::StashDrop(std::string_view repo_root, std::string_view stash_ref) -> std::pair<bool, std::string>
{
  return Local::StashDrop(repo_root, stash_ref);
}

auto GitService::Local::Fetch(std::string_view repo_root, std::string_view remote) -> std::pair<bool, std::string>
{
  std::vector<std::string> args = {"fetch"};
  if (!remote.empty()) {
    args.push_back(std::string(remote));
  }
  std::string out;
  bool ok = RunGit(repo_root, args, &out, true);
  return {ok, out};
}

auto GitService::Fetch(std::string_view repo_root, std::string_view remote) -> std::pair<bool, std::string>
{
  return Local::Fetch(repo_root, remote);
}

auto GitService::Local::Pull(std::string_view repo_root, std::string_view remote, std::string_view branch) -> std::pair<bool, std::string>
{
  std::vector<std::string> args = {"pull"};
  if (!remote.empty()) {
    args.push_back(std::string(remote));
    if (!branch.empty()) {
      args.push_back(std::string(branch));
    }
  }
  std::string out;
  bool ok = RunGit(repo_root, args, &out, true);
  return {ok, out};
}

auto GitService::Pull(std::string_view repo_root, std::string_view remote, std::string_view branch) -> std::pair<bool, std::string>
{
  return Local::Pull(repo_root, remote, branch);
}

auto GitService::Local::Push(std::string_view repo_root, std::string_view remote, std::string_view branch, bool set_upstream) -> std::pair<bool, std::string>
{
  std::vector<std::string> args = {"push"};
  if (set_upstream) {
    args.push_back("-u");
  }
  // A bare `push -u` is refused for a branch without an upstream: name a remote,
  // the only one there is, otherwise origin.
  std::string chosen_remote;
  if (remote.empty() && set_upstream && !branch.empty()) {
    std::string remotes = RunGitCmd(repo_root, {"remote"});
    std::vector<std::string> names;
    for (size_t start = 0; start < remotes.size();) {
      size_t nl = remotes.find('\n', start);
      std::string name = remotes.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
      if (!name.empty()) names.push_back(name);
      if (nl == std::string::npos) break;
      start = nl + 1;
    }
    chosen_remote = names.size() == 1 ? names[0] : "origin";
    remote = chosen_remote;
  }
  if (!remote.empty()) {
    args.push_back(std::string(remote));
    if (!branch.empty()) {
      args.push_back(std::string(branch));
    }
  }
  std::string out;
  bool ok = RunGit(repo_root, args, &out, true);
  return {ok, out};
}

auto GitService::Push(std::string_view repo_root, std::string_view remote, std::string_view branch, bool set_upstream) -> std::pair<bool, std::string>
{
  return Local::Push(repo_root, remote, branch, set_upstream);
}

auto GitService::GetRepoInfo(std::string_view repo_root, std::string_view ref) -> GitRepoInfo
{
  GitRepoInfo info;
  info.is_repo = true;
  info.repo_root = std::string(repo_root);
  info.branches = GetBranches(repo_root, info.current_branch);
  info.status_files = GetStatus(repo_root);
  info.recent_commits = GetCommits(repo_root, 15, ref);
  info.ahead_behind = GetAheadBehind(repo_root);
  info.stashes = GetStashes(repo_root);
  return info;
}

