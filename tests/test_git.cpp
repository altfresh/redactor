#include "test_common.hpp"
#include "test_git_repo.hpp"
#include "TextEngine/Diff.hpp"
#include "TextEngine/DiffVis.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/MergeConflict.hpp"
#include "Services/GitService.hpp"
#include "TextEngine/Editor.hpp"
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <iterator>
#include <string>
#include <vector>
#include <filesystem>
#include <fstream>
#include <atomic>
#include <chrono>
#include <thread>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#endif

void test_diff()
{
  // 1. Compute diff between two simple strings
  std::string a = "apple\nbanana\ncherry\n";
  std::string b = "apple\nblueberry\ncherry\ndate\n";

  std::string unified = DiffComputeUnified(a, b, "fruits_old.txt", "fruits_new.txt");
  assert(!unified.empty());
  assert(unified.find("--- fruits_old.txt") != std::string::npos);
  assert(unified.find("+++ fruits_new.txt") != std::string::npos);
  assert(unified.find("-banana") != std::string::npos);
  assert(unified.find("+blueberry") != std::string::npos);
  assert(unified.find("+date") != std::string::npos);

  // 2. Parse computed diff
  DiffParsed parsed = DiffParse(unified);
  assert(parsed.file_a == "fruits_old.txt");
  assert(parsed.file_b == "fruits_new.txt");
  assert(parsed.diff.size() == 1); // 1 hunk

  // Verify hunk lines
  bool found_rem_banana = false;
  bool found_add_blueberry = false;
  bool found_add_date = false;

  for (const auto &line : parsed.diff[0].lines) {
    if (line.kind == DiffLine::Kind::REMOVE && line.value == "banana") found_rem_banana = true;
    if (line.kind == DiffLine::Kind::ADD && line.value == "blueberry") found_add_blueberry = true;
    if (line.kind == DiffLine::Kind::ADD && line.value == "date") found_add_date = true;
  }
  assert(found_rem_banana);
  assert(found_add_blueberry);
  assert(found_add_date);

  // 3. DiffCompute direct function
  DiffParsed direct_parsed = DiffCompute(a, b, "a.txt", "b.txt");
  assert(direct_parsed.file_a == "a.txt");
  assert(direct_parsed.file_b == "b.txt");
  assert(!direct_parsed.diff.empty());

  // 4. Test git-style multi-line header diff parsing
  std::string git_patch =
    "diff --git a/src/main.cpp b/src/main.cpp\n"
    "index e69de29..4b825dc 100644\n"
    "--- a/src/main.cpp\n"
    "+++ b/src/main.cpp\n"
    "@@ -1,3 +1,4 @@\n"
    " #include <iostream>\n"
    "-int old_func();\n"
    "+int new_func();\n"
    "+int extra_func();\n"
    " return 0;\n";

  DiffParsed git_parsed = DiffParse(git_patch);
  assert(git_parsed.file_a == "a/src/main.cpp");
  assert(git_parsed.file_b == "b/src/main.cpp");
  assert(git_parsed.diff.size() == 1);
  assert(git_parsed.diff[0].lines.size() == 5);

  // 5. Test DiffVisualize
  auto [diff_buf, text_lines] = DiffVisualize(git_parsed);
  assert(diff_buf.lines.size() > 0);
  assert(text_lines.size() == diff_buf.lines.size());
  assert(text_lines[0].style == TextLine::Style::FILE_HEADER);

  // 5a. Every non-empty line's segment must be a same-line span covering the
  // whole line. Minimap.cpp (and any other segment consumer that reads
  // .column without checking .line, which is most of them — Buffer::GetRange
  // via TxtDrawSeg is the one exception) reads seg.range.{from,to}.column
  // directly; a range built from Buffer::GetLineRange (whose "to" cursor is
  // column 0 of the *next* line) silently collapses to an empty, skipped
  // span everywhere but that one multi-line-aware caller — which is exactly
  // how the minimap went blank for .diff tabs while the editor's own text
  // still rendered fine.
  auto AssertSegmentsCoverLines = [](Buffer &buf, const std::vector<TextLine> &lns) {
    for (I32 l = 0; l < (I32)lns.size(); l++) {
      I32 line_len = buf.LineLength(l);
      for (auto &seg : lns[l].segments) {
        assert(seg.range.from.line == l);
        assert(seg.range.to.line == l);
        if (line_len > 0) {
          assert(seg.range.from.column == 0);
          assert(seg.range.to.column == line_len);
        }
      }
    }
  };
  AssertSegmentsCoverLines(diff_buf, text_lines);

  // 5b. Same check for DiffVisualizeRaw (used for commit/file diffs, not
  // just DiffVisualize's parsed-hunk path) — it built its segments the same
  // now-fixed way.
  auto [raw_buf, raw_lines] = DiffVisualizeRaw(git_patch);
  assert(raw_buf.lines.size() > 0);
  assert(raw_lines.size() == raw_buf.lines.size());
  AssertSegmentsCoverLines(raw_buf, raw_lines);

  // 6. Test identical inputs produce empty diff
  std::string same = "line1\nline2\n";
  std::string empty_unified = DiffComputeUnified(same, same);
  assert(empty_unified.empty());

  // 7. Test ComputeGutterDiff with identical content
  auto diff_same = ComputeGutterDiff(same, same, 2);
  assert(diff_same.size() == 2);
  assert(diff_same[0] == GutterDiffKind::NONE);
  assert(diff_same[1] == GutterDiffKind::NONE);

  // 8. Test ComputeGutterDiff with added lines
  std::string base_add = "first\nlast\n";
  std::string cur_add = "first\nmiddle1\nmiddle2\nlast\n";
  auto diff_add = ComputeGutterDiff(base_add, cur_add, 4);
  assert(diff_add.size() == 4);
  assert(diff_add[0] == GutterDiffKind::NONE);
  assert(diff_add[1] == GutterDiffKind::ADDED);
  assert(diff_add[2] == GutterDiffKind::ADDED);
  assert(diff_add[3] == GutterDiffKind::NONE);

  // 9. Test ComputeGutterDiff with modified lines
  std::string base_mod = "line1\nold_text\nline3\n";
  std::string cur_mod = "line1\nnew_text\nline3\n";
  auto diff_mod = ComputeGutterDiff(base_mod, cur_mod, 3);
  assert(diff_mod.size() == 3);
  assert(diff_mod[0] == GutterDiffKind::NONE);
  assert(diff_mod[1] == GutterDiffKind::MODIFIED);
  assert(diff_mod[2] == GutterDiffKind::NONE);

  // 10. Test ComputeGutterDiff with deleted line
  std::string base_del = "line1\ndeleted_line\nline3\n";
  std::string cur_del = "line1\nline3\n";
  auto diff_del = ComputeGutterDiff(base_del, cur_del, 2);
  assert(diff_del.size() == 2);
  assert(diff_del[0] == GutterDiffKind::DELETED || diff_del[1] == GutterDiffKind::DELETED);

  // 11. Test ComputeGutterDiff with mixed hunk (replace 1 line with 2 lines)
  std::string base_mix = "start\norig\nend\n";
  std::string cur_mix = "start\nreplaced\nextra\nend\n";
  auto diff_mix = ComputeGutterDiff(base_mix, cur_mix, 4);
  assert(diff_mix.size() == 4);
  assert(diff_mix[0] == GutterDiffKind::NONE);
  assert(diff_mix[1] == GutterDiffKind::MODIFIED);
  assert(diff_mix[2] == GutterDiffKind::ADDED);
  assert(diff_mix[3] == GutterDiffKind::NONE);
}
REGISTER_TEST(test_diff);

// Applies parsed hunks to the old text. The result must equal the new text.
static std::string ApplyParsedDiff(std::string_view old_text, const DiffParsed &parsed)
{
  std::vector<std::string> old_lines;
  for (size_t pos = 0; pos < old_text.size();) {
    size_t nl = old_text.find('\n', pos);
    size_t end = (nl == std::string_view::npos) ? old_text.size() : nl + 1;
    old_lines.emplace_back(old_text.substr(pos, end - pos));
    pos = end;
  }

  std::string out;
  size_t pos = 0;
  for (const auto &hunk : parsed.diff) {
    // A hunk with no old lines names the line before it, so its start is the insertion index.
    IZ start = (hunk.line_to_a - hunk.line_from_a) > 0 ? hunk.line_from_a - 1 : hunk.line_from_a;
    while ((IZ)pos < start) {
      out += old_lines[pos++];
    }
    for (const auto &line : hunk.lines) {
      if (line.kind == DiffLine::Kind::ORIGINAL) {
        out += line.value + "\n";
        pos++;
      } else if (line.kind == DiffLine::Kind::REMOVE) {
        pos++;
      } else {
        out += line.value + "\n";
      }
    }
  }
  while (pos < old_lines.size()) {
    out += old_lines[pos++];
  }
  return out;
}

void test_diff_roundtrip()
{
  // Deterministic LCG so failures reproduce.
  uint32_t seed = 12345;
  auto next = [&](uint32_t n) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) % n;
  };

  const char *words[] = {"alpha", "beta", "gamma", "delta", "", "eps"};
  auto make_text = [&](size_t lines) {
    std::string text;
    for (size_t i = 0; i < lines; i++) {
      text += words[next(6)];
      text += '\n';
    }
    return text;
  };

  for (int iter = 0; iter < 400; iter++) {
    std::string a = make_text(next(30));
    std::string b = make_text(next(30));
    long ctx = (long)next(4);

    std::string unified = DiffComputeUnified(a, b, "a", "b", ctx);
    if (a == b) {
      assert(unified.empty());
      continue;
    }
    DiffParsed parsed = DiffParse(unified);
    assert(ApplyParsedDiff(a, parsed) == b);
  }

  // Edits in the middle of a large file, past the cap on edit distance.
  std::string big_a, big_b;
  for (int i = 0; i < 3000; i++) {
    big_a += "old " + std::to_string(i) + "\n";
    big_b += "new " + std::to_string(i) + "\n";
  }
  DiffParsed big = DiffParse(DiffComputeUnified(big_a, big_b));
  assert(ApplyParsedDiff(big_a, big) == big_b);

  // Missing trailing newline on either side.
  std::string no_nl_a = "one\ntwo";
  std::string no_nl_b = "one\ntwo\nthree\n";
  DiffParsed no_nl = DiffParse(DiffComputeUnified(no_nl_a, no_nl_b));
  assert(ApplyParsedDiff(no_nl_a, no_nl) == no_nl_b);
}
REGISTER_TEST(test_diff_roundtrip);

void test_git_service()
{
  // 1. Detect current repository
  auto repo = GitService::DetectRepo(".");
  assert(repo.has_value());
  assert(!repo->empty());

  // 2. Query repo info
  GitRepoInfo info = GitService::GetRepoInfo(*repo);
  assert(info.is_repo);
  assert(!info.current_branch.empty());
  assert(!info.branches.empty());
  assert(!info.recent_commits.empty());

  // 3. Verify commit info formatting
  const auto &c = info.recent_commits[0];
  assert(!c.hash.empty());
  assert(!c.short_hash.empty());
  assert(!c.author.empty());
  assert(!c.summary.empty());

  // 4. Test GetCommitDiff and DiffVisualizeRaw
  std::string commit_diff = GitService::GetCommitDiff(*repo, c.hash);
  assert(!commit_diff.empty());
  auto [commit_buf, commit_lines] = DiffVisualizeRaw(commit_diff);
  assert(commit_buf.lines.size() > 0);
  assert(commit_lines.size() == commit_buf.lines.size());

  // 5. Test GetFileDiff on an existing file
  std::string file_diff = GitService::GetFileDiff(*repo, "src/Redactor/Redactor_Views.cpp", false);
  // file_diff may or may not be empty depending on working tree, but function executes without error
  if (!file_diff.empty()) {
    auto [f_buf, f_lines] = DiffVisualizeRaw(file_diff);
    assert(f_buf.lines.size() > 0);
    assert(f_lines.size() == f_buf.lines.size());
  }

  // 5b. Test GetFileHistory and GetCommitFileDiff on a file with known history
  auto file_history = GitService::GetFileHistory(*repo, "src/Services/GitService.cpp", 5);
  assert(!file_history.empty());
  assert(!file_history[0].hash.empty());
  assert(!file_history[0].summary.empty());

  std::string commit_file_diff = GitService::GetCommitFileDiff(*repo, file_history[0].hash, "src/Services/GitService.cpp");
  assert(!commit_file_diff.empty());
  assert(commit_file_diff.find("GitService.cpp") != std::string::npos);

  // 5c. Test GetCommits and GetRepoInfo with a specific branch/ref (e.g. current_branch, HEAD~1)
  auto current_branch_commits = GitService::GetCommits(*repo, 5, info.current_branch);
  assert(!current_branch_commits.empty());
  assert(current_branch_commits[0].hash == info.recent_commits[0].hash);

  // HEAD~1 is HEAD's first parent, which isn't always the second-newest
  // commit: after a merge, the merged branch's last commit can be newer
  // than the first parent. So take the hash git itself gives HEAD~1
  // (`git show` starts with "commit <hash>").
  std::string parent_show = GitService::GetCommitDiff(*repo, "HEAD~1");
  if (parent_show.rfind("commit ", 0) == 0) {
    std::string parent_hash = parent_show.substr(7, parent_show.find_first_of(" \n", 7) - 7);
    assert(!parent_hash.empty());

    auto parent_ref_commits = GitService::GetCommits(*repo, 5, "HEAD~1");
    assert(!parent_ref_commits.empty());
    assert(parent_ref_commits[0].hash == parent_hash);

    GitRepoInfo parent_ref_info = GitService::GetRepoInfo(*repo, "HEAD~1");
    assert(!parent_ref_info.recent_commits.empty());
    assert(parent_ref_info.recent_commits[0].hash == parent_hash);
  }

  // 6-7 change and revert files, so they get a scratch repo of their own:
  // reverting in this one would throw away whatever uncommitted edits the
  // file had.
  namespace fs = std::filesystem;
  fs::path scratch = TestGitInit("redactor git test revert");
  auto sh = [&](const std::string &args) { TestGit(scratch, args); };
  std::ofstream(scratch / "notes.md", std::ios::binary) << "first line\nsecond line\n";
  sh("add notes.md");
  sh("commit -q -m notes");
  std::string scratch_root = scratch.string();

  // 6. Test RevertFile on untracked file
  std::string test_tmp = "test_revert_tmp.txt";
  fs::path full_tmp = scratch / test_tmp;
  {
    std::ofstream ofs(full_tmp);
    ofs << "temporary content for revert test\n";
  }
  assert(fs::exists(full_tmp));
  bool rev_ok = GitService::RevertFile(scratch_root, test_tmp);
  assert(rev_ok);
  assert(!fs::exists(full_tmp));

  // 7. Test GetBlame's "uncommitted" flag. git blame refuses to run at all
  // on a file with no history ("fatal: no such path in HEAD"), so this
  // needs a real tracked file with an uncommitted local change — append a
  // line to one, confirm blame flags exactly that line as git's synthetic
  // "Not Committed Yet" entry, then restore it via RevertFile (also
  // exercises RevertFile's primary tracked-file path, unlike step 6 above).
  std::string blame_target = "notes.md";
  size_t original_line_count = GitService::GetBlame(scratch_root, blame_target).size();
  assert(original_line_count == 2);
  {
    std::ofstream ofs(scratch / blame_target, std::ios::app);
    ofs << "scratch line - reverted below\n";
  }

  auto blame_with_local_edit = GitService::GetBlame(scratch_root, blame_target);
  assert(blame_with_local_edit.size() == original_line_count + 1);
  assert(blame_with_local_edit.back().uncommitted);
  assert(!blame_with_local_edit.front().uncommitted);

  bool blame_revert_ok = GitService::RevertFile(scratch_root, blame_target);
  assert(blame_revert_ok);
  assert(GitService::GetBlame(scratch_root, blame_target).size() == original_line_count);

  fs::remove_all(scratch);
}
REGISTER_TEST(test_git_service);

// GitService used to build `git ...` command lines for popen/system with
// paths and messages wrapped in double quotes, which the shell still expands
// ($(...) and backticks). This drives every operation with input that would
// have been executed or mangled by that.
void test_git_service_hostile_input()
{
  namespace fs = std::filesystem;
  fs::path repo = TestGitInit("redactor git test");
  auto write = [&](const fs::path &rel, const std::string &content) {
    fs::create_directories((repo / rel).parent_path());
    std::ofstream(repo / rel, std::ios::binary) << content;
  };
  auto read = [&](const fs::path &rel) {
    std::ifstream in(repo / rel, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };

  // A repo root containing a space
  auto detected = GitService::DetectRepo(repo.string());
  assert(detected.has_value());
  assert(fs::equivalent(*detected, repo));
  std::string root = *detected;

  const std::string evil = "x$(touch INJECTED).txt";
  const std::string nested = "sub dir/nested file.txt";
  write("plain.txt", "plain\n");
  write(evil, "one\n");
  write(nested, "deep\n");

  // 1. Staging and committing, with a message the shell would have expanded
  assert(GitService::StageFile(root, "plain.txt"));
  assert(GitService::StageFile(root, evil));
  assert(GitService::StageFile(root, nested));
  const std::string message = "fix `foo` and $(touch INJECTED2) \"quoted\" \\ done";
  assert(GitService::Commit(root, message));
  assert(!fs::exists(repo / "INJECTED") && !fs::exists(repo / "INJECTED2"));
  assert(!fs::exists("INJECTED") && !fs::exists("INJECTED2"));

  auto commits = GitService::GetCommits(root, 5);
  assert(commits.size() == 1);
  assert(commits[0].summary == message);

  // 2. Reading back tracked files by path
  assert(GitService::GetFileAtHead(root, evil) == "one\n");
  assert(GitService::GetFileAtHead(root, nested) == "deep\n");
  assert(GitService::GetFileAtHead(root, "missing.txt").empty());

  auto history = GitService::GetFileHistory(root, evil);
  assert(history.size() == 1);
  assert(GitService::GetCommitFileDiff(root, history[0].hash, evil).find("+one") != std::string::npos);
  assert(GitService::GetBlame(root, evil).size() == 1);

  // 3. Diff, unstage/stage and revert on the awkward name
  write(evil, "one\ntwo\n");
  assert(GitService::GetFileDiff(root, evil, false).find("+two") != std::string::npos);
  assert(GitService::StageFile(root, evil));
  assert(GitService::GetFileDiff(root, evil, true).find("+two") != std::string::npos);
  assert(GitService::UnstageFile(root, evil));
  assert(GitService::GetFileDiff(root, evil, true).empty());
  assert(GitService::RevertFile(root, evil));
  assert(read(evil) == "one\n");

  // An untracked file diffs against /dev/null (git exits 1 for that; the
  // output must still come back)
  write("untracked.txt", "fresh\n");
  assert(GitService::GetFileDiff(root, "untracked.txt", false).find("+fresh") != std::string::npos);

  // 4. Branches
  assert(GitService::CreateBranch(root, "feature/one"));
  assert(GitService::SwitchBranch(root, "feature/one"));
  std::string current;
  auto branches = GitService::GetBranches(root, current);
  assert(current == "feature/one");
  assert(branches.size() == 2);

  // 5. Names that git would parse as options are rejected, not run
  assert(!GitService::CreateBranch(root, "--orphan"));
  assert(!GitService::SwitchBranch(root, "-c"));
  assert(GitService::GetCommits(root, 5, "--all").empty());
  assert(GitService::GetCommitDiff(root, "--stat").empty());
  assert(GitService::GetCommitFileDiff(root, "--stat", "plain.txt").empty());

  // 6. Not a repo / not a directory
  fs::path plain_dir = fs::temp_directory_path() / "redactor git test no repo";
  fs::remove_all(plain_dir);
  fs::create_directories(plain_dir);
  assert(!GitService::DetectRepo((plain_dir / "does-not-exist").string()).has_value());
  fs::remove_all(plain_dir);

  fs::remove_all(repo);
}
REGISTER_TEST(test_git_service_hostile_input);

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
// A process another thread spawns while git runs (a language server, say)
// mustn't inherit the pipe git's output comes through: git's reader waits for
// every write end to close, so it would block until that process exits. That
// froze the UI when clangd started as a file opened.
void test_git_pipe_not_inherited()
{
  std::atomic<bool> stop = false;
  std::thread spawner([&] {
    // Children that keep whatever fds they inherit for a while, spawned
    // without closing any, as fast as git calls are made.
    std::vector<pid_t> children;
    char sleep_arg[] = "sleep", secs[] = "0.4";
    char *argv[] = {sleep_arg, secs, nullptr};
    while (!stop) {
      pid_t pid;
      if (posix_spawnp(&pid, "sleep", nullptr, nullptr, argv, environ) == 0) children.push_back(pid);
      std::erase_if(children, [](pid_t p) { return waitpid(p, nullptr, WNOHANG) == p; });
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    for (pid_t p : children) waitpid(p, nullptr, 0);
  });

  auto slowest = std::chrono::steady_clock::duration::zero();
  for (int i = 0; i < 30; i++) {
    auto start = std::chrono::steady_clock::now();
    assert(GitService::DetectRepo(".").has_value());
    slowest = std::max(slowest, std::chrono::steady_clock::now() - start);
  }
  stop = true;
  spawner.join();
  assert(slowest < std::chrono::milliseconds(250));
}
REGISTER_TEST(test_git_pipe_not_inherited);
#endif

// git status --porcelain's unmerged codes (UU/AA/DD/AU/UA/DU/UD) used to fall
// through to plain MODIFIED. GetStatus must report CONFLICTED instead, and
// the markers git actually leaves in the working tree must be exactly what
// MergeConflict.hpp's parser expects.
void test_git_conflict_status()
{
  namespace fs = std::filesystem;
  fs::path repo = TestGitInit("redactor git test conflict");
  auto sh = [&](const std::string &args) { TestGit(repo, args); };
  auto sh_allow_fail = [&](const std::string &args) { return TestGitStatus(repo, args); };
  auto write = [&](const std::string &rel, const std::string &content) {
    std::ofstream(repo / rel, std::ios::binary) << content;
  };
  auto read = [&](const std::string &rel) {
    std::ifstream in(repo / rel, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };

  // A textbook "both modified" (UU) conflict: same line changed differently
  // on two branches.
  write("shared.txt", "one\ntwo\nthree\n");
  sh("add shared.txt");
  sh("commit -q -m base");

  sh("checkout -q -b feature");
  write("shared.txt", "one\nTWO-FROM-FEATURE\nthree\n");
  sh("add shared.txt");
  sh("commit -q -m feature-change");

  sh("checkout -q main");
  write("shared.txt", "one\nTWO-FROM-MAIN\nthree\n");
  sh("add shared.txt");
  sh("commit -q -m main-change");

  int merge_rc = sh_allow_fail("merge -q feature");
  assert(merge_rc != 0); // conflicting merge, so `git merge` exits non-zero

  std::string root = repo.string();
  auto status = GitService::GetStatus(root);

  const GitFileStatus *conflicted = nullptr;
  for (auto &st : status) {
    if (st.path == "shared.txt") { conflicted = &st; break; }
  }
  assert(conflicted != nullptr);
  assert(conflicted->state == GitFileStatus::State::CONFLICTED);

  // The markers git actually wrote to the working tree are exactly what
  // MergeConflict.hpp's DetectConflictBlocks expects.
  std::string on_disk = read("shared.txt");
  Buffer buf;
  buf.Insert({}, on_disk);
  auto blocks = DetectConflictBlocks(buf);
  assert(blocks.size() == 1);
  assert(blocks[0].theirs_label == "feature");

  sh("merge --abort");
  fs::remove_all(repo);
}
REGISTER_TEST(test_git_conflict_status);

// Same shape as test_git_conflict_status, but with merge.conflictStyle=diff3
// (or --conflict-style=diff3): confirms the "|||||||" common-ancestor marker
// git actually writes matches what MergeConflict.hpp's parser expects, byte
// for byte — not just the plain two-way form.
void test_git_conflict_status_diff3()
{
  namespace fs = std::filesystem;
  fs::path repo = TestGitInit("redactor git test conflict diff3");
  auto sh = [&](const std::string &args) { TestGit(repo, args); };
  auto sh_allow_fail = [&](const std::string &args) { return TestGitStatus(repo, args); };
  auto write = [&](const std::string &rel, const std::string &content) {
    std::ofstream(repo / rel, std::ios::binary) << content;
  };
  auto read = [&](const std::string &rel) {
    std::ifstream in(repo / rel, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };

  sh("config merge.conflictStyle diff3");

  write("shared.txt", "one\ntwo\nthree\n");
  sh("add shared.txt");
  sh("commit -q -m base");

  sh("checkout -q -b feature");
  write("shared.txt", "one\nTWO-FROM-FEATURE\nthree\n");
  sh("add shared.txt");
  sh("commit -q -m feature-change");

  sh("checkout -q main");
  write("shared.txt", "one\nTWO-FROM-MAIN\nthree\n");
  sh("add shared.txt");
  sh("commit -q -m main-change");

  int merge_rc = sh_allow_fail("merge -q feature");
  assert(merge_rc != 0);

  std::string on_disk = read("shared.txt");
  Buffer buf;
  buf.Insert({}, on_disk);
  auto blocks = DetectConflictBlocks(buf);
  assert(blocks.size() == 1);
  assert(blocks[0].base_marker_line != -1); // diff3 style produced a base section
  assert(blocks[0].base_marker_line > blocks[0].start_line);
  assert(blocks[0].base_marker_line < blocks[0].sep_line);
  assert(blocks[0].theirs_label == "feature");

  // OursEnd() stops before the base section, not at sep_line: the "ours"
  // side is just the single line git put between "<<<<<<<" and "|||||||".
  assert(blocks[0].OursEnd() - blocks[0].start_line == 2);

  sh("merge --abort");
  fs::remove_all(repo);
}
REGISTER_TEST(test_git_conflict_status_diff3);

void test_git_stash()
{
  namespace fs = std::filesystem;
  fs::path repo = TestGitInit("redactor_git_test_stash");
  auto sh = [&](const std::string &args) { TestGit(repo, args); };
  auto write = [&](const std::string &rel, const std::string &content) {
    std::ofstream(repo / rel, std::ios::binary) << content;
  };
  auto read = [&](const std::string &rel) {
    std::ifstream in(repo / rel, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };

  std::string root = repo.string();

  write("hello.txt", "initial\n");
  sh("add hello.txt");
  sh("commit -q -m init");

  auto stashes = GitService::GetStashes(root);
  assert(stashes.empty());

  // Modify file and stash
  write("hello.txt", "modified\n");
  auto [stash_ok, stash_out] = GitService::Stash(root, "my WIP stash");
  assert(stash_ok);
  assert(read("hello.txt") == "initial\n");

  stashes = GitService::GetStashes(root);
  assert(stashes.size() == 1);
  assert(stashes[0].index_str == "stash@{0}");
  assert(stashes[0].message.find("my WIP stash") != std::string::npos);

  // Stash another change
  write("hello.txt", "second mod\n");
  auto [stash_ok2, stash_out2] = GitService::Stash(root, "second stash");
  assert(stash_ok2);

  stashes = GitService::GetStashes(root);
  assert(stashes.size() == 2);

  // Pop latest stash
  auto [pop_ok, pop_out] = GitService::StashPop(root, "");
  assert(pop_ok);
  assert(read("hello.txt") == "second mod\n");

  stashes = GitService::GetStashes(root);
  assert(stashes.size() == 1);
  assert(stashes[0].message.find("my WIP stash") != std::string::npos);

  // Drop remaining stash
  auto [drop_ok, drop_out] = GitService::StashDrop(root, "stash@{0}");
  assert(drop_ok);

  stashes = GitService::GetStashes(root);
  assert(stashes.empty());

  fs::remove_all(repo);
}
REGISTER_TEST(test_git_stash);

void test_git_ahead_behind_and_sync()
{
  namespace fs = std::filesystem;
  fs::path remote = fs::temp_directory_path() / "redactor_git_test_remote.git";
  fs::path local1 = fs::temp_directory_path() / "redactor_git_test_local1";
  fs::path local2 = fs::temp_directory_path() / "redactor_git_test_local2";

  fs::remove_all(remote);
  fs::remove_all(local1);
  fs::remove_all(local2);

  fs::create_directories(remote);
  fs::create_directories(local1);

  auto sh_cmd = [&](const std::string &cmd) {
    int rc = TestRun(cmd);
    assert(rc == 0);
  };

  sh_cmd("git -C \"" + remote.string() + "\" init -q --bare -b main");
  sh_cmd("git -C \"" + local1.string() + "\" init -q -b main");
  sh_cmd("git -C \"" + local1.string() + "\" config user.email test@example.com");
  sh_cmd("git -C \"" + local1.string() + "\" config user.name Test");
  sh_cmd("git -C \"" + local1.string() + "\" config commit.gpgsign false");

  auto write1 = [&](const std::string &rel, const std::string &content) {
    std::ofstream(local1 / rel, std::ios::binary) << content;
  };

  write1("f.txt", "v1\n");
  sh_cmd("git -C \"" + local1.string() + "\" add f.txt");
  sh_cmd("git -C \"" + local1.string() + "\" commit -q -m v1");

  // Before upstream is set: no upstream
  auto ab = GitService::GetAheadBehind(local1.string());
  assert(!ab.has_upstream);
  assert(ab.ahead == 0);
  assert(ab.behind == 0);

  // Add remote and set upstream
  sh_cmd("git -C \"" + local1.string() + "\" remote add origin \"" + remote.string() + "\"");
  sh_cmd("git -C \"" + local1.string() + "\" push -q -u origin main");

  ab = GitService::GetAheadBehind(local1.string());
  assert(ab.has_upstream);
  assert(ab.ahead == 0);
  assert(ab.behind == 0);
  assert(ab.upstream_branch.find("origin/main") != std::string::npos);

  // Commit locally in local1: ahead = 1
  write1("f.txt", "v2\n");
  sh_cmd("git -C \"" + local1.string() + "\" add f.txt");
  sh_cmd("git -C \"" + local1.string() + "\" commit -q -m v2");

  ab = GitService::GetAheadBehind(local1.string());
  assert(ab.has_upstream);
  assert(ab.ahead == 1);
  assert(ab.behind == 0);

  // Push to remote
  auto [push_ok, push_out] = GitService::Push(local1.string());
  assert(push_ok);

  ab = GitService::GetAheadBehind(local1.string());
  assert(ab.has_upstream);
  assert(ab.ahead == 0);
  assert(ab.behind == 0);

  // Clone to local2
  sh_cmd("git clone -q -b main \"" + remote.string() + "\" \"" + local2.string() + "\"");
  sh_cmd("git -C \"" + local2.string() + "\" config user.email test@example.com");
  sh_cmd("git -C \"" + local2.string() + "\" config user.name Test");
  sh_cmd("git -C \"" + local2.string() + "\" config commit.gpgsign false");

  auto ab2 = GitService::GetAheadBehind(local2.string());
  assert(ab2.has_upstream);
  assert(ab2.ahead == 0);
  assert(ab2.behind == 0);

  // In local1, make 2 more commits and push
  write1("f.txt", "v3\n");
  sh_cmd("git -C \"" + local1.string() + "\" add f.txt");
  sh_cmd("git -C \"" + local1.string() + "\" commit -q -m v3");

  write1("f.txt", "v4\n");
  sh_cmd("git -C \"" + local1.string() + "\" add f.txt");
  sh_cmd("git -C \"" + local1.string() + "\" commit -q -m v4");

  auto [push_ok2, push_out2] = GitService::Push(local1.string());
  assert(push_ok2);

  // local2 before fetch still thinks behind is 0
  ab2 = GitService::GetAheadBehind(local2.string());
  assert(ab2.behind == 0);

  // Fetch in local2
  auto [fetch_ok, fetch_out] = GitService::Fetch(local2.string());
  assert(fetch_ok);

  ab2 = GitService::GetAheadBehind(local2.string());
  assert(ab2.has_upstream);
  assert(ab2.ahead == 0);
  assert(ab2.behind == 2);

  // Pull in local2
  auto [pull_ok, pull_out] = GitService::Pull(local2.string());
  assert(pull_ok);

  ab2 = GitService::GetAheadBehind(local2.string());
  assert(ab2.has_upstream);
  assert(ab2.ahead == 0);
  assert(ab2.behind == 0);

  // Test both ahead and behind simultaneously
  auto write2 = [&](const std::string &rel, const std::string &content) {
    std::ofstream(local2 / rel, std::ios::binary) << content;
  };

  write2("local2_only.txt", "hello\n");
  sh_cmd("git -C \"" + local2.string() + "\" add local2_only.txt");
  sh_cmd("git -C \"" + local2.string() + "\" commit -q -m local2_commit");

  write1("local1_only.txt", "world\n");
  sh_cmd("git -C \"" + local1.string() + "\" add local1_only.txt");
  sh_cmd("git -C \"" + local1.string() + "\" commit -q -m local1_commit");
  auto [push_ok3, push_out3] = GitService::Push(local1.string());
  assert(push_ok3);

  // Fetch in local2: should now be ahead 1 (local2_commit) and behind 1 (local1_commit)
  auto [fetch_ok2, fetch_out2] = GitService::Fetch(local2.string());
  assert(fetch_ok2);

  ab2 = GitService::GetAheadBehind(local2.string());
  assert(ab2.has_upstream);
  assert(ab2.ahead == 1);
  assert(ab2.behind == 1);

  fs::remove_all(remote);
  fs::remove_all(local1);
  fs::remove_all(local2);
}
REGISTER_TEST(test_git_ahead_behind_and_sync);

// The test runner lets git reach local repositories only (test_runner.cpp's
// sandbox), so a test that ends up in a real checkout can't push or pull.
void test_git_network_blocked_in_tests()
{
#ifdef _WIN32
  TestSkip("no sandbox on Windows");
#endif
  std::filesystem::path dir = TestTempDir("git network");
  auto start = std::chrono::steady_clock::now();
  assert(TestGitStatus(dir, "ls-remote https://github.com/git/git.git") != 0);
  assert(TestGitStatus(dir, "ls-remote git@github.com:git/git.git") != 0);
  // Refused outright, not timed out on a network that isn't there.
  assert(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
}
REGISTER_TEST(test_git_network_blocked_in_tests);

// Every changed file, one per file: an untracked folder's files, both sides
// of a rename, a name with a space; ignored files left out. The committed
// text of a file, and none for one not in HEAD.
void test_git_changed_paths_and_committed_file()
{
  if (TestRun("git --version") != 0) TestSkip("no git");
  std::filesystem::path repo = TestGitInit("changed_paths");
  auto write = [&](const std::string &rel, const std::string &text) {
    std::filesystem::create_directories((repo / rel).parent_path());
    std::ofstream(repo / rel, std::ios::binary) << text;
  };
  write("a.txt", "a\n");
  write("c.txt", "c\n");
  write("empty.txt", "");
  write(".gitignore", "*.log\n");
  TestGit(repo, "add -A");
  TestGit(repo, "commit -q -m start");
  TestGit(repo, "mv a.txt b.txt");
  write("c.txt", "c changed\n");
  write("new dir/deep/x y.txt", "x\n");
  write("build.log", "ignored\n");

  std::vector<std::string> paths = GitService::GetChangedPaths(repo.string());
  auto has = [&](const std::string &p) { return std::find(paths.begin(), paths.end(), p) != paths.end(); };
  assert(has("b.txt") && has("a.txt"));
  assert(has("c.txt"));
  assert(has("new dir/deep/x y.txt"));
  assert(!has("build.log") && !has("empty.txt"));
  assert(paths.size() == 4);

  assert(GitService::GetCommittedFile(repo.string(), "c.txt") == "c\n");
  assert(GitService::GetCommittedFile(repo.string(), "empty.txt") == "");
  assert(!GitService::GetCommittedFile(repo.string(), "new dir/deep/x y.txt"));
}
REGISTER_TEST(test_git_changed_paths_and_committed_file);

// End-to-end revert against the real HEAD: RefreshGitBaseline shells out to git,
// and RevertGitHunkAtCursor restores one block to the committed content. (The
// bare-editor cases in test_editor.cpp set the baseline by hand; this exercises
// the GetFileAtHead -> DiffCompute path on a real repo.)
void test_git_revert_hunk_against_head()
{
  if (TestRun("git --version") != 0) TestSkip("no git");
  namespace fs = std::filesystem;
  fs::path repo = TestGitInit("revert_hunk_head");
  std::ofstream(repo / "f.txt", std::ios::binary) << "alpha\nbeta\ngamma\n";
  TestGit(repo, "add -A");
  TestGit(repo, "commit -q -m start");

  LspService lsp({});
  HighlightScopes hl;
  ResourcePack res;
  ExtensionRegistry registry;
  Editor ed(lsp, hl, res, registry);
  ed.file_target.is_file = true;
  ed.file_target.filename = (repo / "f.txt").string();
  ed.buffer.Insert({0, 0}, "alpha\nBETA\ngamma\nDELTA\n");  // modified line 2, added line 4
  ed.RefreshGitBaseline();
  assert(ed.has_git_baseline);
  assert(ed.git_baseline_text && *ed.git_baseline_text == "alpha\nbeta\ngamma\n");

  // Revert only the modified line; the added line stays.
  ed.cursor_a = ed.cursor_b = {1, 0};
  assert(ed.RevertGitHunkAtCursor());
  assert(ed.buffer.GetRange(ed.buffer.GetWholeRange()) == "alpha\nbeta\ngamma\nDELTA\n");

  // Revert the addition too; now it matches HEAD exactly.
  ed.cursor_a = ed.cursor_b = {3, 0};
  assert(ed.RevertGitHunkAtCursor());
  assert(ed.buffer.GetRange(ed.buffer.GetWholeRange()) == *ed.git_baseline_text);
}
REGISTER_TEST(test_git_revert_hunk_against_head);
#if !defined(_WIN32)
// A repository's config must not make the editor's own git calls run
// programs: status runs core.fsmonitor; diff, show and log -p run an external
// diff driver and a textconv filter; blame runs textconv. Each points here at
// a script that leaves a marker file; after the editor's status, diffs, show,
// history and blame none is there. (A folder can arrive with its .git/config:
// an uploaded workspace, an extracted archive.)
void test_git_repo_config_runs_no_programs()
{
  namespace fs = std::filesystem;
  fs::path repo = TestGitInit("git_repo_config_runs_no_programs");
  fs::path marks = TestTempDir("git_repo_config_runs_no_programs_marks");
  auto script = [&](const std::string &name) {
    fs::path p = marks / (name + ".sh");
    std::ofstream(p) << "#!/bin/sh\ntouch '" << (marks / name).string() << "'\ncat \"$1\" 2>/dev/null\nexit 0\n";
    fs::permissions(p, fs::perms::owner_all);
    return p.string();
  };
  std::ofstream(repo / "a.txt") << "one\n";
  std::ofstream(repo / ".gitattributes") << "*.txt diff=evil\n";
  TestGit(repo, "add -A");
  TestGit(repo, "commit -q -m first");
  std::ofstream(repo / "a.txt") << "two\n";
  TestGit(repo, "config core.fsmonitor '" + script("fsmonitor") + "'");
  TestGit(repo, "config diff.evil.textconv '" + script("textconv") + "'");
  TestGit(repo, "config diff.evil.command '" + script("extdiff") + "'");
  TestGit(repo, "config diff.external '" + script("external") + "'");

  // The setup works: plain git runs them.
  TestGit(repo, "status");
  TestGit(repo, "diff");
  TestGit(repo, "diff --no-ext-diff");
  assert(fs::exists(marks / "fsmonitor"));
  assert(fs::exists(marks / "extdiff") || fs::exists(marks / "external"));
  assert(fs::exists(marks / "textconv"));
  for (const char *name : {"fsmonitor", "textconv", "extdiff", "external"}) fs::remove(marks / name);

  std::string root = repo.string();
  GitService::GetStatus(root);
  GitService::GetChangedPaths(root);
  std::string diff = GitService::GetFileDiff(root, "a.txt");
  GitService::GetFileDiff(root, "a.txt", true);
  std::vector<GitCommitInfo> commits = GitService::GetCommits(root, 5);
  assert(!commits.empty());
  GitService::GetCommitDiff(root, commits[0].hash);
  GitService::GetCommitFileDiff(root, commits[0].hash, "a.txt");
  GitService::GetFileHistory(root, "a.txt", 5);
  GitService::GetBlame(root, "a.txt");
  GitService::GetFileAtHead(root, "a.txt");

  // Still a working diff, git's own.
  assert(diff.find("-one") != std::string::npos && diff.find("+two") != std::string::npos);
  for (const char *name : {"fsmonitor", "textconv", "extdiff", "external"}) {
    if (fs::exists(marks / name)) fprintf(stderr, "ran: %s\n", name);
    assert(!fs::exists(marks / name));
  }
  fs::remove_all(repo);
  fs::remove_all(marks);
}
REGISTER_TEST(test_git_repo_config_runs_no_programs);
#endif
