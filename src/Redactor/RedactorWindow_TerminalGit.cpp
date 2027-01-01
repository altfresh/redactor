#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "TerminalTab.hpp"
#include "Services/GitService.hpp"
#include "Basics/RefCnt.hpp"
#include "Terminal/TerminalUI.hpp"
#include "Doctor/Doctor.hpp"
#include "SDL3/SDL_timer.h"
#include "SDL3/SDL_video.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#ifndef _WIN32
#include <unistd.h>
#endif

// Whether an OSC 7 host is this machine: none, localhost, or its name (a
// shell over ssh names the other one).
static bool _IsLocalHost(const std::string &host)
{
  auto same = [](std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
      return std::tolower((unsigned char)x) == std::tolower((unsigned char)y);
    });
  };
  if (host.empty() || same(host, "localhost")) return true;
#ifdef _WIN32
  const char *name = std::getenv("COMPUTERNAME");
  return name && same(host, name);
#else
  char name[256] = {};
  if (gethostname(name, sizeof(name) - 1) != 0) return false;
  return same(host, name);
#endif
}

// The directory a local shell said it's in (OSC 7), if it still exists.
std::string RedactorWindow::TerminalCwd(const TerminalUI &term)
{
  if (term.remote_client || term.m_vt.cwd.empty() || !_IsLocalHost(term.m_vt.cwd_host)) return "";
  std::error_code ec;
  return std::filesystem::is_directory(term.m_vt.cwd, ec) ? term.m_vt.cwd : "";
}

// Every frame: terminals read their shell's output whether drawn or not,
// and what they asked to show (OSC 9 / 777 notifications) becomes a toast;
// one in a window without focus flashes it too.
void RedactorWindow::PumpTerminals()
{
  for (Box<TerminalUI> *slot : this->AllTerminals()) {
    Box<TerminalUI> &term = *slot;
    term->Pump();
    if (term->m_vt.notifications.empty()) continue;
    TerminalUI *ptr = term.get();
    for (auto &note : term->m_vt.notifications) {
      std::string text = note.title.empty() ? note.body : note.body.empty() ? note.title : note.title + ": " + note.body;
      this->ShowToast(text, Toast::Level::INFO, [this, ptr] {
        for (Box<TerminalUI> *other : this->AllTerminals()) {
          Box<TerminalUI> &t = *other;
          if (t.get() == ptr) this->FocusTerminal(ptr);
        }
      });
    }
    term->m_vt.notifications.clear();
    if (!(SDL_GetWindowFlags(this->sdl_window) & SDL_WINDOW_INPUT_FOCUS)) {
      SDL_FlashWindow(this->sdl_window, SDL_FLASH_UNTIL_FOCUSED);
    }
  }
}

// Same repository, branch and changed files (what onGitChanged reports).
static bool SameGitState(const GitRepoInfo &a, const GitRepoInfo &b)
{
  if (a.is_repo != b.is_repo || a.repo_root != b.repo_root || a.current_branch != b.current_branch) return false;
  if (a.status_files.size() != b.status_files.size()) return false;
  for (size_t i = 0; i < a.status_files.size(); i++) {
    const GitFileStatus &x = a.status_files[i];
    const GitFileStatus &y = b.status_files[i];
    if (x.path != y.path || x.state != y.state || x.is_staged != y.is_staged) return false;
  }
  return true;
}

// Only what the status bar (branch), the file tree (status colors) and onGitChanged
// read. Touches no window state, so a worker may run it.
static GitRepoInfo GatherGitInfo(const std::string &repo_root)
{
  GitRepoInfo info;
  info.is_repo = true;
  info.repo_root = repo_root;
  GitService::GetBranches(repo_root, info.current_branch);
  info.status_files = GitService::GetStatus(repo_root);
  return info;
}

void RedactorWindow::ApplyGitInfo(const std::string &repo_root, GitRepoInfo fresh)
{
  if (!SameGitState(this->git.info, fresh)) this->app->ext_host.git.NotifyChanged(this);
  this->git.info = std::move(fresh);
  this->git.last_refresh_time = SDL_GetTicks();
  this->git.last_repo_root = repo_root;
}

void RedactorWindow::RefreshGitInfo(const std::string &repo_root, bool force, bool refresh_baselines)
{
  Uint64 now = SDL_GetTicks();
  if (!force && repo_root == this->git.last_repo_root && (now - this->git.last_refresh_time < 2000)) {
    return;
  }
  this->ApplyGitInfo(repo_root, GatherGitInfo(repo_root));
  if (refresh_baselines) {
    for (auto &ed : this->app->editor_controller.editors) {
      if (ed) ed->RefreshGitBaseline();
    }
  }
}

// Keeps the git state (the file tree's colors, the status bar branch, the git plugin
// panel) current: every 2 seconds, one read at a time, run on a worker. The worker
// touches only its job; the result is applied here, on the UI thread.
void RedactorWindow::PollGitInfo()
{
  if (this->git.poll_job) {
    if (!this->git.poll_job->done) return;
    RefCnt<GitState::PollJob> job = this->git.poll_job;
    this->git.poll_job = RefCnt<GitState::PollJob>();
    // No repository (any more): clear it, so the status bar doesn't keep an old branch.
    this->ApplyGitInfo(job->repo_root.value_or(""), job->repo_root ? std::move(job->info) : GitRepoInfo{});
    return;
  }

  Uint64 now = SDL_GetTicks();
  if (now - this->git.last_poll_time < 2000) return;
  this->git.last_poll_time = now;
  if (!this->file_tree.has_value() || this->file_tree->GetRoot() == nullptr) return;

  RefCnt<GitState::PollJob> job = RefCnt<GitState::PollJob>::Make();
  this->git.poll_job = job;
  std::string cwd = GetProjectRoot(*this);
  this->app->job_pool.Enqueue([job, cwd]() {
    job->repo_root = GitService::DetectRepo(cwd);
    if (job->repo_root) job->info = GatherGitInfo(*job->repo_root);
  }, [job]() { job->done = true; });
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
  // One in a pane: its tab, not the panel.
  for (DockNode *leaf : this->dock.GetAllLeaves()) {
    for (size_t i = 0; i < leaf->tabs.size(); i++) {
      TerminalView *view = TerminalViewOf(this->app->editor_controller.GetEditorAt(leaf->tabs[i]));
      if (!view || view->term.get() != term) continue;
      this->dock.SelectTab(leaf->id, i);
      this->dock.active_leaf_id = leaf->id;
      this->FocusPane();
      return;
    }
  }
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
  this->BlurTextFields();
}

void RedactorWindow::BlurTextFields()
{
  this->search_view.query_input.focused = false;
  this->search_view.path_input.focused = false;
  this->search_view.replace_input.focused = false;
  AgentBlur(*this);
  this->search.buf.focused = false;
  this->search.replace_buf.focused = false;
  this->keybindings_view.filter_input.focused = false;
  this->outline.filter.focused = false;
}

std::vector<Box<TerminalUI> *> RedactorWindow::AllTerminals()
{
  std::vector<Box<TerminalUI> *> all;
  for (auto &term : this->terminals) all.push_back(&term);
  for (DockNode *leaf : this->dock.GetAllLeaves()) {
    for (int tab : leaf->tabs) {
      if (TerminalView *view = TerminalViewOf(this->app->editor_controller.GetEditorAt(tab))) all.push_back(&view->term);
    }
  }
  return all;
}

TerminalUI* RedactorWindow::PaneTerminal()
{
  TerminalView *view = TerminalViewOf(this->GetEditor());
  return view ? view->term.get() : nullptr;
}

TerminalUI* RedactorWindow::FocusedTerminal()
{
  return this->PaneTerminalHasKeys() ? this->PaneTerminal() : this->terminal_ui;
}

void RedactorWindow::SyncPaneTerminals()
{
  TerminalUI *focused = this->PaneTerminalHasKeys() ? this->PaneTerminal() : nullptr;
  for (DockNode *leaf : this->dock.GetAllLeaves()) {
    for (int tab : leaf->tabs) {
      TerminalView *view = TerminalViewOf(this->app->editor_controller.GetEditorAt(tab));
      if (view) view->term->is_focused = view->term.get() == focused;
    }
  }
}

void RedactorWindow::FocusPane()
{
  for (auto &term : this->terminals) {
    term->is_focused = false;
    term->focus_requested = false;
  }
  // The panel's terminal follows the focused element each frame.
  this->focus.focused_element_hash = 0;
  this->BlurTextFields();
  if (Editor *ed = this->GetEditor()) ed->Focus();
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

Box<TerminalUI> RedactorWindow::MakeTerminal(const std::string &dir)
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
    std::string cwd = dir;
    // Where the shell in the active tab is (OSC 7), then the open folder,
    // then the launch folder.
    if (TerminalUI *from = this->FocusedTerminal(); cwd.empty() && from) cwd = TerminalCwd(*from);
    if (cwd.empty() && this->file_tree.has_value() && this->file_tree->GetRoot()) cwd = GetProjectRoot(*this);
    if (cwd.empty()) cwd = this->app->terminal_dir.empty() ? "." : this->app->terminal_dir;
    term = Box<TerminalUI>::Make(this->app->config.terminal_cmd, term_colorscheme, cwd);
  }

  term->title = "Terminal";
  return term;
}

TerminalUI* RedactorWindow::CreateTerminal(const std::string &dir)
{
  Box<TerminalUI> term = this->MakeTerminal(dir);
  term->title = "Terminal " + std::to_string(this->terminals.size() + 1);
  this->terminals.push_back(std::move(term));
  this->active_terminal_idx = this->terminals.size() - 1;
  this->terminal_ui = this->terminals[this->active_terminal_idx].get();
  if (this->split_terminal) {
    this->split_right_idx = this->active_terminal_idx;
  }
  return this->terminal_ui;
}

void RedactorWindow::MoveIdleTerminalsToRemote()
{
  RemoteClient *remote = this->app->remote_client.get();
  if (!remote || !remote->IsConnected()) return;

  for (Box<TerminalUI> *slot : this->AllTerminals()) {
    TerminalUI &old_term = **slot;
    if (old_term.has_input || !old_term.remote_session_id.empty()) continue;
    auto sid = remote->TermStart(80, 25);
    if (!sid) return; // the server starts none: the others would fail too
    Box<TerminalUI> term = Box<TerminalUI>::Make(remote, *sid, old_term.colorscheme);
    term->title = old_term.title;
    term->is_focused = old_term.is_focused;
    if (this->terminal_ui == &old_term) this->terminal_ui = term.get();
    *slot = std::move(term);
  }
}

// Called when a folder is opened. A local terminal the user hasn't typed into
// is restarted in the folder (typing `cd` would clash with a running program);
// one in use keeps its session and a new terminal opens in the folder instead.
void RedactorWindow::OpenTerminalsInFolder(const std::string &dir)
{
  if (this->app->remote_client && this->app->remote_client->IsConnected()) return;

  bool in_folder = false;
  for (Box<TerminalUI> *slot : this->AllTerminals()) {
    TerminalUI &old_term = **slot;
    if (old_term.has_input || !old_term.remote_session_id.empty()) continue;
    if (old_term.cwd == dir) {
      in_folder = true;
      continue;
    }
    Box<TerminalUI> term = Box<TerminalUI>::Make(this->app->config.terminal_cmd, old_term.colorscheme, dir);
    term->title = old_term.title;
    if (this->terminal_ui == &old_term) this->terminal_ui = term.get();
    *slot = std::move(term);
    in_folder = true;
  }
  // (A desktop window has its shells in panes, and no panel until asked.)
  if (!in_folder && !this->app->desktop_mode) this->CreateTerminal(dir);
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
