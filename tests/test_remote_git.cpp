#include "test_common.hpp"
#include "test_git_repo.hpp"
#include "Services/GitService.hpp"
#include "Services/RemoteClient.hpp"
#include "Redactor/RedactorServer.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>

void test_remote_git_forwarding()
{
  namespace fs = std::filesystem;
  // A real git repo locally in a temp directory, with an initial commit
  fs::path root = TestGitInit("test_remote_git_forwarding");
  std::ofstream(root / "initial.txt") << "initial commit\n";
  TestGit(root, "add initial.txt");
  TestGit(root, "commit -q -m \"Initial commit\"");

  RedactorServer server;
  server.workspace_dir = fs::weakly_canonical(root).string();

  RemoteClient client;
  client.SetDirectDispatcher([&server](const std::string &raw, const std::string &cid) {
    return server.HandleJsonRpc(raw, cid);
  }, "test-client-git");

  assert(client.IsConnected());

  // Attach client to GitService
  GitService::SetRemoteClient(&client);

  // 1. DetectRepo
  auto detected = GitService::DetectRepo(root.string());
  assert(detected.has_value());
  assert(*detected == server.workspace_dir);

  // 2. GetBranches
  std::string cur_branch;
  auto branches = GitService::GetBranches(*detected, cur_branch);
  assert(!branches.empty());
  assert(!cur_branch.empty());

  // 3. Make a change and test GetStatus
  std::ofstream(root / "staged_file.txt") << "content\n";
  auto status_before = GitService::GetStatus(*detected);
  bool found_untracked = false;
  for (const auto &f : status_before) {
    if (f.path == "staged_file.txt" && f.state == GitFileStatus::State::UNTRACKED) found_untracked = true;
  }
  assert(found_untracked);

  // 4. StageFile
  bool stage_ok = GitService::StageFile(*detected, "staged_file.txt");
  assert(stage_ok);

  auto status_after = GitService::GetStatus(*detected);
  bool found_staged = false;
  for (const auto &f : status_after) {
    if (f.path == "staged_file.txt" && f.is_staged) found_staged = true;
  }
  assert(found_staged);

  // 5. Commit
  bool commit_ok = GitService::Commit(*detected, "Add staged_file.txt via remote git");
  assert(commit_ok);

  // 6. GetCommits
  auto commits = GitService::GetCommits(*detected, 5);
  assert(!commits.empty());
  assert(commits[0].summary == "Add staged_file.txt via remote git");

  // 7. GetFileDiff
  std::ofstream(root / "staged_file.txt") << "modified content\n";
  std::string diff = GitService::GetFileDiff(*detected, "staged_file.txt", false);
  assert(diff.find("+modified content") != std::string::npos);

  // Reset GitService remote client
  GitService::SetRemoteClient(nullptr);
  fs::remove_all(root);
}
REGISTER_TEST(test_remote_git_forwarding);
