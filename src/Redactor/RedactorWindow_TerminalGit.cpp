#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Redactor/GitService.hpp"
#include "Basics/RefCnt.hpp"
#include "Terminal/TerminalUI.hpp"
#include "Doctor/Doctor.hpp"
#include "SDL3/SDL_timer.h"
#include <algorithm>

void RedactorWindow::RefreshGitInfo(const std::string &repo_root, bool force, bool refresh_baselines)
{
  Uint64 now = SDL_GetTicks();
  if (!force && repo_root == this->git.last_repo_root && (now - this->git.last_refresh_time < 2000)) {
    return;
  }
  if (repo_root != this->git.last_repo_root) {
    this->git.commit_display_limit = 15;
    this->git.history_ref.clear();
  }
  this->git.info = GitService::GetRepoInfo(repo_root, this->git.history_ref);
  if (!this->git.history_ref.empty() || this->git.commit_display_limit > 15) {
    this->git.info.recent_commits = GitService::GetCommits(repo_root, this->git.commit_display_limit, this->git.history_ref);
  }
  this->git.last_refresh_time = now;
  this->git.last_repo_root = repo_root;
  if (refresh_baselines) {
    for (auto &ed : this->app->editor_controller.editors) {
      if (ed) ed->RefreshGitBaseline();
    }
  }
}

void RedactorWindow::AsyncGitFetch(const std::string &remote)
{
  if (this->git.is_syncing) {
    this->ShowToast("Git: Operation already in progress", Toast::Level::WARN);
    return;
  }
  std::string repo_root = this->git.info.repo_root;
  if (repo_root.empty()) return;
  this->git.is_syncing = true;
  this->git.sync_status = "Fetching...";
  this->ShowToast("Git: Fetching...", Toast::Level::INFO);

  auto result = RefCnt<std::pair<bool, std::string>>::Make();
  this->app->job_pool.Enqueue(
    [repo_root, remote, result]() {
      *result = GitService::Fetch(repo_root, remote);
    },
    [this, repo_root, result]() {
      this->git.is_syncing = false;
      this->git.sync_status.clear();
      if (result->first) {
        this->ShowToast("Git: Fetch completed", Toast::Level::INFO);
      } else {
        std::string err = result->second.empty() ? "Fetch failed" : result->second;
        this->ShowToast("Git Fetch Failed", Toast::Level::FAILED);
        this->error_view.Error("Git Fetch", err);
      }
      this->RefreshGitInfo(repo_root, true);
    }
  );
}

void RedactorWindow::AsyncGitPull(const std::string &remote, const std::string &branch)
{
  if (this->git.is_syncing) {
    this->ShowToast("Git: Operation already in progress", Toast::Level::WARN);
    return;
  }
  std::string repo_root = this->git.info.repo_root;
  if (repo_root.empty()) return;
  this->git.is_syncing = true;
  this->git.sync_status = "Pulling...";
  this->ShowToast("Git: Pulling...", Toast::Level::INFO);

  auto result = RefCnt<std::pair<bool, std::string>>::Make();
  this->app->job_pool.Enqueue(
    [repo_root, remote, branch, result]() {
      *result = GitService::Pull(repo_root, remote, branch);
    },
    [this, repo_root, result]() {
      this->git.is_syncing = false;
      this->git.sync_status.clear();
      if (result->first) {
        this->ShowToast("Git: Pull completed", Toast::Level::INFO);
        this->app->disk_check_due = true; // open files the pull changed
      } else {
        std::string err = result->second.empty() ? "Pull failed" : result->second;
        this->ShowToast("Git Pull Failed", Toast::Level::FAILED);
        this->error_view.Error("Git Pull", err);
      }
      this->RefreshGitInfo(repo_root, true, true);
    }
  );
}

void RedactorWindow::AsyncGitPush(const std::string &remote, const std::string &branch, bool set_upstream)
{
  if (this->git.is_syncing) {
    this->ShowToast("Git: Operation already in progress", Toast::Level::WARN);
    return;
  }
  std::string repo_root = this->git.info.repo_root;
  if (repo_root.empty()) return;
  this->git.is_syncing = true;
  this->git.sync_status = "Pushing...";
  this->ShowToast("Git: Pushing...", Toast::Level::INFO);

  bool auto_upstream = set_upstream || !this->git.info.ahead_behind.has_upstream;
  std::string branch_to_push = branch.empty() ? this->git.info.current_branch : branch;

  auto result = RefCnt<std::pair<bool, std::string>>::Make();
  this->app->job_pool.Enqueue(
    [repo_root, remote, branch_to_push, auto_upstream, result]() {
      *result = GitService::Push(repo_root, remote, branch_to_push, auto_upstream);
    },
    [this, repo_root, result]() {
      this->git.is_syncing = false;
      this->git.sync_status.clear();
      if (result->first) {
        this->ShowToast("Git: Push completed", Toast::Level::INFO);
      } else {
        std::string err = result->second.empty() ? "Push failed" : result->second;
        this->ShowToast("Git Push Failed", Toast::Level::FAILED);
        this->error_view.Error("Git Push", err);
      }
      this->RefreshGitInfo(repo_root, true);
    }
  );
}

void RedactorWindow::GitStash(const std::string &message)
{
  std::string repo_root = this->git.info.repo_root;
  if (repo_root.empty()) return;
  auto [ok, out] = GitService::Stash(repo_root, message);
  if (ok) {
    this->ShowToast("Git: Stashed changes", Toast::Level::INFO);
  } else {
    this->ShowToast("Git Stash Failed", Toast::Level::FAILED);
    this->error_view.Error("Git Stash", out.empty() ? "Failed to stash changes" : out);
  }
  this->RefreshGitInfo(repo_root, true, true);
}

void RedactorWindow::GitStashPop(const std::string &stash_ref)
{
  std::string repo_root = this->git.info.repo_root;
  if (repo_root.empty()) return;
  auto [ok, out] = GitService::StashPop(repo_root, stash_ref);
  if (ok) {
    this->ShowToast("Git: Applied and dropped stash", Toast::Level::INFO);
  } else {
    this->ShowToast("Git Stash Pop Failed", Toast::Level::FAILED);
    this->error_view.Error("Git Stash Pop", out.empty() ? "Failed to pop stash" : out);
  }
  this->RefreshGitInfo(repo_root, true, true);
}

void RedactorWindow::GitStashDrop(const std::string &stash_ref)
{
  std::string repo_root = this->git.info.repo_root;
  if (repo_root.empty()) return;
  auto [ok, out] = GitService::StashDrop(repo_root, stash_ref);
  if (ok) {
    this->ShowToast("Git: Dropped stash", Toast::Level::INFO);
  } else {
    this->ShowToast("Git Stash Drop Failed", Toast::Level::FAILED);
    this->error_view.Error("Git Stash Drop", out.empty() ? "Failed to drop stash" : out);
  }
  this->RefreshGitInfo(repo_root, true);
}

TerminalUI* RedactorWindow::GetActiveTerminal()
{
  if (this->terminals.empty()) {
    return this->CreateTerminal();
  }
  if (this->active_terminal_idx >= this->terminals.size()) {
    this->active_terminal_idx = this->terminals.size() - 1;
  }
  this->terminal_ui = this->terminals[this->active_terminal_idx].get();
  return this->terminal_ui;
}

TerminalUI* RedactorWindow::GetLeftTerminal()
{
  if (this->terminals.empty()) return nullptr;
  if (!this->split_terminal || this->terminals.size() < 2) return this->GetActiveTerminal();
  if (this->split_left_idx >= this->terminals.size()) this->split_left_idx = 0;
  return this->terminals[this->split_left_idx].get();
}

TerminalUI* RedactorWindow::GetRightTerminal()
{
  if (!this->split_terminal || this->terminals.size() < 2) return nullptr;
  if (this->split_right_idx >= this->terminals.size() || this->split_right_idx == this->split_left_idx) {
    this->split_right_idx = (this->split_left_idx == 0) ? 1 : 0;
  }
  return this->terminals[this->split_right_idx].get();
}

void RedactorWindow::FocusTerminal(TerminalUI *term)
{
  if (!term) return;
  this->layout.show_term = true;
  for (size_t i = 0; i < this->terminals.size(); i++) {
    if (this->terminals[i].get() == term) {
      this->active_terminal_idx = i;
      this->terminal_ui = term;
      break;
    }
  }
  term->is_focused = true;
  term->focus_requested = true;
  if (Editor *ed = this->GetEditor()) ed->is_focused = false;
  this->search_view.query_input.focused = false;
  this->search_view.path_input.focused = false;
  this->sqlite_view.path_input.focused = false;
  this->sqlite_view.table_filter_input.focused = false;
  AgentBlur(*this);
  this->git.commit_input_active = false;
  this->search.buf.focused = false;
  this->search.replace_buf.focused = false;
  this->keybindings_view.filter_input.focused = false;
  this->outline.filter.focused = false;
}

void RedactorWindow::FocusTerminalIndex(size_t index)
{
  if (index >= this->terminals.size()) return;
  if (this->split_terminal && this->terminals.size() >= 2) {
    if (index == this->split_left_idx) {
      this->active_terminal_idx = this->split_left_idx;
    } else if (index == this->split_right_idx) {
      this->active_terminal_idx = this->split_right_idx;
    } else {
      if (this->active_terminal_idx == this->split_right_idx) {
        this->split_right_idx = index;
      } else {
        this->split_left_idx = index;
      }
      this->active_terminal_idx = index;
    }
  } else {
    this->active_terminal_idx = index;
  }
  this->terminal_ui = this->terminals[this->active_terminal_idx].get();
  this->FocusTerminal(this->terminal_ui);
}

void RedactorWindow::ToggleSplitTerminal()
{
  if (this->split_terminal) {
    this->split_terminal = false;
    return;
  }
  if (this->terminals.empty()) {
    this->CreateTerminal();
  }
  if (this->terminals.size() < 2) {
    this->CreateTerminal();
    this->split_left_idx = 0;
    this->split_right_idx = 1;
    this->active_terminal_idx = 1;
  } else {
    this->split_left_idx = this->active_terminal_idx;
    this->split_right_idx = (this->split_left_idx == 0) ? 1 : 0;
  }
  this->split_terminal = true;
  this->terminal_ui = this->terminals[this->active_terminal_idx].get();
  this->FocusTerminal(this->terminal_ui);
}

TerminalUI* RedactorWindow::CreateTerminal(const std::string &dir)
{
  TermColorscheme term_colorscheme = {};
  auto term_colorscheme_result = this->app->config.GetTermColorscheme();
  if (std::holds_alternative<TermColorscheme>(term_colorscheme_result)) {
    term_colorscheme = std::get<TermColorscheme>(term_colorscheme_result);
  }

  Box<TerminalUI> term;
  if (this->app->remote_client && this->app->remote_client->IsConnected()) {
    auto sid = this->app->remote_client->TermStart(80, 25);
    if (sid) {
      term = Box<TerminalUI>::Make(this->app->remote_client.get(), *sid, term_colorscheme);
    }
  }

  if (!term) {
    // The open folder wins once there is one; before that, the launch folder.
    std::string cwd = dir;
    if (cwd.empty() && this->file_tree.has_value() && this->file_tree->GetRoot()) cwd = GetProjectRoot(*this);
    if (cwd.empty()) cwd = this->app->terminal_dir.empty() ? "." : this->app->terminal_dir;
    term = Box<TerminalUI>::Make(this->app->config.terminal_cmd, term_colorscheme, cwd);
  }

  term->title = "Terminal " + std::to_string(this->terminals.size() + 1);
  this->terminals.push_back(std::move(term));
  this->active_terminal_idx = this->terminals.size() - 1;
  this->terminal_ui = this->terminals[this->active_terminal_idx].get();
  if (this->split_terminal) {
    this->split_right_idx = this->active_terminal_idx;
  }
  return this->terminal_ui;
}

// Called when a folder is opened. A local terminal the user hasn't typed into
// is restarted in the folder (typing `cd` would clash with a running program);
// one in use keeps its session and a new terminal opens in the folder instead.
void RedactorWindow::OpenTerminalsInFolder(const std::string &dir)
{
  if (this->app->remote_client && this->app->remote_client->IsConnected()) return;

  bool in_folder = false;
  for (size_t i = 0; i < this->terminals.size(); i++) {
    TerminalUI &old_term = *this->terminals[i];
    if (old_term.has_input || !old_term.remote_session_id.empty()) continue;
    if (old_term.cwd == dir) {
      in_folder = true;
      continue;
    }
    Box<TerminalUI> term = Box<TerminalUI>::Make(this->app->config.terminal_cmd, old_term.colorscheme, dir);
    term->title = old_term.title;
    if (this->terminal_ui == &old_term) this->terminal_ui = term.get();
    this->terminals[i] = std::move(term);
    in_folder = true;
  }
  if (!in_folder) this->CreateTerminal(dir);
}

void RedactorWindow::CloseTerminal(size_t index)
{
  if (index >= this->terminals.size()) return;
  this->terminals.erase(this->terminals.begin() + index);
  if (this->terminals.empty()) {
    this->layout.show_term = false;
    this->terminal_ui = nullptr;
    this->active_terminal_idx = 0;
    this->split_terminal = false;
    this->split_left_idx = 0;
    this->split_right_idx = 0;
    if (this->GetEditor()) this->GetEditor()->is_focused = true;
  } else if (this->terminals.size() == 1) {
    this->split_terminal = false;
    this->active_terminal_idx = 0;
    this->split_left_idx = 0;
    this->split_right_idx = 0;
    this->terminal_ui = this->terminals[0].get();
  } else {
    auto adjust = [index](size_t &idx, size_t max_size) {
      if (idx > index) idx--;
      else if (idx == index && idx >= max_size) idx = max_size - 1;
      if (idx >= max_size) idx = max_size - 1;
    };
    adjust(this->active_terminal_idx, this->terminals.size());
    adjust(this->split_left_idx, this->terminals.size());
    adjust(this->split_right_idx, this->terminals.size());
    if (this->split_left_idx == this->split_right_idx) {
      this->split_right_idx = (this->split_left_idx == 0) ? 1 : 0;
    }
    this->terminal_ui = this->terminals[this->active_terminal_idx].get();
  }
}

// Moves the terminal tab at `from` to position `to`, shifting the tabs in
// between; the active terminal stays active wherever it ends up.
void RedactorWindow::MoveTerminal(size_t from, size_t to)
{
  if (from >= this->terminals.size() || to >= this->terminals.size() || from == to) return;
  TerminalUI *active = this->terminals[this->active_terminal_idx].get();
  TerminalUI *left = (this->split_left_idx < this->terminals.size()) ? this->terminals[this->split_left_idx].get() : nullptr;
  TerminalUI *right = (this->split_right_idx < this->terminals.size()) ? this->terminals[this->split_right_idx].get() : nullptr;
  auto first = this->terminals.begin();
  if (from < to) {
    std::rotate(first + from, first + from + 1, first + to + 1);
  } else {
    std::rotate(first + to, first + from, first + from + 1);
  }
  for (size_t i = 0; i < this->terminals.size(); i++) {
    if (this->terminals[i].get() == active) this->active_terminal_idx = i;
    if (this->terminals[i].get() == left) this->split_left_idx = i;
    if (this->terminals[i].get() == right) this->split_right_idx = i;
  }
}
