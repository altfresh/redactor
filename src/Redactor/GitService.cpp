#include "GitService.hpp"
#include "Doctor/Doctor.hpp"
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
static bool RunGit(std::string_view repo_root, const std::vector<std::string> &args, std::string *out)
{
#if defined(__EMSCRIPTEN__)
  (void)repo_root; (void)args; (void)out;
  return false;
#else
  std::vector<std::string> full = {"git", "-C", std::string(repo_root)};
  full.insert(full.end(), args.begin(), args.end());

  std::vector<char *> argv;
  for (std::string &arg : full) argv.push_back(arg.data());
  argv.push_back(nullptr);

#if defined(_WIN32)
  SDL_PropertiesID props = SDL_CreateProperties();
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, out ? SDL_PROCESS_STDIO_APP : SDL_PROCESS_STDIO_NULL);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_Process *proc = SDL_CreateProcessWithProperties(props);
  SDL_DestroyProperties(props);
  if (!proc) return false;

  if (out) {
    size_t size = 0;
    void *data = SDL_ReadProcess(proc, &size, nullptr);
    if (data) {
      out->assign((const char *)data, size);
      SDL_free(data);
    }
  }
  int exit_code = -1;
  SDL_WaitProcess(proc, true, &exit_code);
  SDL_DestroyProcess(proc);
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

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
  if (out) {
    posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, pipe_fds[0]);
    posix_spawn_file_actions_addclose(&actions, pipe_fds[1]);
  } else {
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
  }

  pid_t pid = -1;
  int spawn_result = posix_spawnp(&pid, "git", &actions, nullptr, argv.data(), environ);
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

auto GitService::DetectRepo(std::string_view search_path) -> std::optional<std::string>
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

auto GitService::GetStatus(std::string_view repo_root) -> std::vector<GitFileStatus>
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

auto GitService::GetCommits(std::string_view repo_root, int max_count, std::string_view ref) -> std::vector<GitCommitInfo>
{
  std::vector<std::string> args = {"log", "-n", std::to_string(max_count), "--pretty=format:%H|%h|%an|%ar|%s"};
  if (!ref.empty()) {
    if (!IsPlainRevArg(ref)) return {};
    args.push_back(std::string(ref));
    args.push_back("--");
  }
  return ParseCommitLog(RunGitCmd(repo_root, args));
}

auto GitService::GetFileHistory(std::string_view repo_root, std::string_view rel_path, int max_count) -> std::vector<GitCommitInfo>
{
  std::string raw = RunGitCmd(repo_root, {"log", "--follow", "-n", std::to_string(max_count),
    "--pretty=format:%H|%h|%an|%ar|%s", "--", std::string(rel_path)});
  return ParseCommitLog(raw);
}

auto GitService::GetCommitFileDiff(std::string_view repo_root, std::string_view hash, std::string_view rel_path) -> std::string
{
  if (!IsPlainRevArg(hash)) return "";
  return RunGitCmd(repo_root, {"show", std::string(hash), "--", std::string(rel_path)});
}

auto GitService::GetBlame(std::string_view repo_root, std::string_view rel_path) -> std::vector<GitBlameLine>
{
  std::vector<GitBlameLine> result;
  // --line-porcelain repeats the full commit metadata for every single
  // line (rather than only on a commit's first appearance, like plain -p),
  // which is more verbose but means each entry can be parsed independently
  // without tracking previously-seen commits across the whole file.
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
      // Header: "<40-char hash> <orig-line> <final-line> [<num-lines>]"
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

auto GitService::GetBranches(std::string_view repo_root, std::string &current_branch) -> std::vector<std::string>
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

auto GitService::StageFile(std::string_view repo_root, std::string_view rel_path) -> bool
{
  return RunGitAction(repo_root, {"add", "--", std::string(rel_path)});
}

auto GitService::UnstageFile(std::string_view repo_root, std::string_view rel_path) -> bool
{
  return RunGitAction(repo_root, {"restore", "--staged", "--", std::string(rel_path)});
}

auto GitService::StageAll(std::string_view repo_root) -> bool
{
  return RunGitAction(repo_root, {"add", "-A"});
}

auto GitService::Commit(std::string_view repo_root, std::string_view message) -> bool
{
  return RunGitAction(repo_root, {"commit", "-m", std::string(message)});
}

auto GitService::SwitchBranch(std::string_view repo_root, std::string_view branch_name) -> bool
{
  if (!IsPlainRevArg(branch_name)) return false;
  return RunGitAction(repo_root, {"switch", std::string(branch_name)});
}

auto GitService::CreateBranch(std::string_view repo_root, std::string_view branch_name) -> bool
{
  if (!IsPlainRevArg(branch_name)) return false;
  return RunGitAction(repo_root, {"branch", std::string(branch_name)});
}

auto GitService::GetCommitDiff(std::string_view repo_root, std::string_view hash) -> std::string
{
  if (!IsPlainRevArg(hash)) return "";
  return RunGitCmd(repo_root, {"show", std::string(hash)});
}

auto GitService::GetFileDiff(std::string_view repo_root, std::string_view rel_path, bool staged) -> std::string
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

auto GitService::RevertFile(std::string_view repo_root, std::string_view rel_path) -> bool
{
  // First attempt: checkout from HEAD (discards both staged and unstaged changes for tracked files)
  bool ok = RunGitAction(repo_root, {"checkout", "HEAD", "--", std::string(rel_path)});
  if (!ok) {
    // Fallback: checkout -- without HEAD (useful if initial commit has not been made yet)
    ok = RunGitAction(repo_root, {"checkout", "--", std::string(rel_path)});
  }
  if (!ok) {
    // Untracked file: clean it
    ok = RunGitAction(repo_root, {"clean", "-f", "--", std::string(rel_path)});
  }
  if (!ok) {
    std::error_code ec;
    std::filesystem::path full = std::filesystem::path(repo_root) / rel_path;
    ok = std::filesystem::remove(full, ec);
  }
  return ok;
}

auto GitService::GetFileAtHead(std::string_view repo_root, std::string_view rel_path) -> std::string
{
  // "<rev>:<path>" is git's own syntax and always uses '/', even on Windows.
  std::string spec = "HEAD:" + std::filesystem::path(rel_path).generic_string();
  return RunGitCmd(repo_root, {"show", spec});
}

auto GitService::GetRepoInfo(std::string_view repo_root, std::string_view ref) -> GitRepoInfo
{
  GitRepoInfo info;
  info.is_repo = true;
  info.repo_root = std::string(repo_root);
  info.branches = GetBranches(repo_root, info.current_branch);
  info.status_files = GetStatus(repo_root);
  info.recent_commits = GetCommits(repo_root, 15, ref);
  return info;
}
