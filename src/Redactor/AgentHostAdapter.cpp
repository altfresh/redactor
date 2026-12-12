#include "AgentHost.hpp"
#include "AgentView.hpp"
#include "Acp/AcpClient.hpp"
#include "Basics/Box.hpp"
#include "Basics/FS.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Services/GitService.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/Editor.hpp"
#include <filesystem>

static bool _AgentSamePath(const std::string &a, const std::string &b)
{
  std::error_code ec;
  auto norm = [&](const std::string &p) { return std::filesystem::absolute(p, ec).lexically_normal(); };
  return a == b || norm(a) == norm(b);
}

// The editor showing `path` as a file, if one is open (not a review tab).
static Editor *_FindFileEditor(RedactorApp &app, const std::string &path)
{
  for (auto &ed : app.editor_controller.editors) {
    if (ed->file_target.is_file && !ed->review && _AgentSamePath(ed->file_target.filename, path)) {
      return ed.get();
    }
  }
  return nullptr;
}

// The unfinished review tab named `tab_name`, if open.
static Editor *_AgentUnfinishedReview(RedactorApp &app, const std::string &tab_name)
{
  for (auto &ed : app.editor_controller.editors) {
    if (ed->review && !ed->review->finished && ed->review->tab_name == tab_name) return ed.get();
  }
  return nullptr;
}

// Writes `path` straight to the disk, creating its folder. "" on success.
static std::string _WriteDisk(const std::string &path, const std::string &content)
{
  std::error_code dir_ec;
  std::filesystem::create_directories(std::filesystem::path(path).parent_path(), dir_ec);
  std::string data = content;
  if (!FS::WriteRawFile(path, {(U8*)data.data(), data.size()})) {
    return "Couldn't write " + path;
  }
  return "";
}

AgentHost MakeAgentHost(RedactorWindow &window)
{
  RedactorApp &app = *window.app;
  AgentHost host;
  host.openFileText = [&app](const std::string &path) -> std::optional<std::string> {
    if (Editor *ed = _FindFileEditor(app, path)) return ed->buffer.GetRange(ed->buffer.GetWholeRange());
    return std::nullopt;
  };
  host.writeOpenFile = [&app](const std::string &path, const std::string &content, std::string &error) -> bool {
    Editor *ed = _FindFileEditor(app, path);
    if (!ed) return false;
    BufferCurs end = ed->buffer.GetEndCursor();
    ed->ApplyTextEdits({LspTextEdit{0, 0, end.line, end.column, content}});
    error = ed->Save(Editor::SaveBy::TOOL) ? "" : "Couldn't save " + path;
    return true;
  };
  host.replaceOpenFile = [&app](const std::string &path, const std::string &content, bool &unsaved_kept,
                                std::string &error) -> bool {
    Editor *ed = _FindFileEditor(app, path);
    if (!ed) return false;
    unsaved_kept = ed->is_dirty;
    error = ed->ReplaceFileText(content) ? "" : "Couldn't save " + path;
    return true;
  };
  host.checkOpenFile = [&app](const std::string &path) {
    if (Editor *ed = _FindFileEditor(app, path)) ed->CheckDisk();
  };

  host.openReview = [&window, &app](const std::string &path, const std::string &tab_name, const std::string &original,
                              const std::string &proposed,
                              std::function<void(AgentReviewOutcome, const std::string &)> on_finish) -> bool {
    if (!app.lsp_service) return false;
    auto ed = Box<Editor>::Make(*app.lsp_service, app.hl, window.res.pack, app.ext_registry);
    ed->StartReview(path, tab_name, app.ext_registry.FindByPath(path), original, proposed);
    ed->review->write_file = false; // the agent applies its own edit once allowed
    ed->review->on_finish = [on_finish = std::move(on_finish)](ReviewOutcome outcome, const std::string &written) {
      AgentReviewOutcome mapped = AgentReviewOutcome::CLOSED;
      switch (outcome) {
        case ReviewOutcome::SAVED: mapped = AgentReviewOutcome::SAVED; break;
        case ReviewOutcome::REJECTED: mapped = AgentReviewOutcome::REJECTED; break;
        case ReviewOutcome::CLOSED: mapped = AgentReviewOutcome::CLOSED; break;
      }
      on_finish(mapped, written);
    };
    OpenEditorTab(window, std::move(ed));
    return true;
  };
  host.hasOpenReview = [&app](const std::string &tab_name) { return _AgentUnfinishedReview(app, tab_name) != nullptr; };
  host.closeReview = [&window, &app](const std::string &tab_name) {
    if (Editor *ed = _AgentUnfinishedReview(app, tab_name)) CloseEditorEverywhere(app, ed);
  };
  host.agentOnly = [&app]() { return app.agent_only; };
  host.agentDir = [&app]() { return app.agent_dir; };
  host.fileExclude = [&app]() -> const std::vector<std::string> & { return app.config.editor.file_exclude; };
  host.agentChoices = [&app]() { return AgentChoices(app.config); };
  host.templates = [&app]() -> const std::vector<std::string> & { return app.config.agent_templates; };
  host.addTemplate = [&app](const std::string &text) {
    app.config.agent_templates.push_back(text);
    app.SaveConfig();
  };
  host.optionPrefs = [&app]() -> const std::map<std::string, std::string> & { return app.agent_option_prefs; };
  host.setOptionPref = [&app](const std::string &key, const std::string &value) { app.agent_option_prefs[key] = value; };
  host.lastAgentChoice = [&app]() { return app.agent_choice; };
  host.setLastAgentChoice = [&app](const std::string &choice) { app.agent_choice = choice; };
  host.sessionState = [&app](const std::string &key) { return app.crash_recovery.GetSessionState(key); };
  host.setSessionState = [&app](const std::string &key, const std::string &value) {
    app.crash_recovery.SetSessionState(key, value);
  };

  host.treeRoot = [&window]() -> std::optional<std::string> {
    if (window.file_tree.has_value() && window.file_tree->GetRoot()) return window.file_tree->GetRoot()->path.string();
    return std::nullopt;
  };
  host.treeFiles = [&window]() {
    std::vector<std::string> files;
    if (!window.file_tree.has_value()) return files;
    for (const auto &node : window.file_tree->nodes) {
      if (node.is_directory || node.is_ignored) continue;
      files.push_back(node.path.string());
    }
    return files;
  };
  host.activeFilePath = [&window]() -> std::optional<std::string> {
    Editor *ed = window.GetEditor();
    if (ed && ed->file_target.is_file) return ed->file_target.filename;
    return std::nullopt;
  };
  host.selection = [&window]() {
    ClaudeSelectionInfo info = GetClaudeSelectionInfo(window);
    AgentSelection selection;
    selection.has_file = info.has_file;
    selection.file = std::move(info.file);
    selection.start_line = info.start_line;
    selection.start_col = info.start_col;
    selection.end_line = info.end_line;
    selection.end_col = info.end_col;
    selection.text = std::move(info.text);
    return selection;
  };

  host.closeReviews = [&window, &app](const std::string &prefix) {
    for (;;) {
      Editor *stale = nullptr;
      for (auto &ed : app.editor_controller.editors) {
        if (ed->review && !ed->review->finished && ed->review->tab_name.rfind(prefix, 0) == 0) {
          stale = ed.get();
          break;
        }
      }
      if (!stale) break;
      CloseEditorEverywhere(app, stale);
    }
  };
  return host;
}

void WireAgentFileDelegates(const AgentHost &host, AcpClientDelegates &delegates)
{
  // Agents that read and write through the client go through open tabs: they
  // see unsaved changes, and their edits land in the buffer (with undo) as well
  // as on disk.
  delegates.readTextFile = [host](const std::string &path) -> std::optional<std::string> {
    if (std::optional<std::string> text = host.openFileText(path)) return text;
    return FS::ReadRawFileString(path);
  };
  delegates.writeTextFile = [host](const std::string &path, const std::string &content) -> std::string {
    std::string error;
    if (host.writeOpenFile(path, content, error)) return error;
    return _WriteDisk(path, content);
  };
  // The review was made from the file, so an open tab's unsaved changes aren't
  // in the user's version: they stay (Editor::ReplaceFileText).
  delegates.overrideEdit = [host](const std::string &path, const std::string &content,
                                  bool &unsaved_kept) -> std::string {
    std::string error;
    if (host.replaceOpenFile(path, content, unsaved_kept, error)) return error;
    return _WriteDisk(path, content);
  };
  // Agents that edit the disk themselves (Claude Code, opencode): open tabs look
  // now rather than at the next check (Editor::CheckDisk reloads, or flags a tab
  // with unsaved changes of its own).
  delegates.fileChanged = [host](const std::string &path) { host.checkOpenFile(path); };
  // What a turn's commands changed is found through git (AcpClient::AddCommandChanges).
  delegates.changedFiles = [](const std::string &dir) -> std::optional<std::vector<std::string>> {
    std::optional<std::string> root = GitService::DetectRepo(dir);
    if (!root) return std::nullopt;
    std::vector<std::string> paths;
    for (const std::string &rel : GitService::GetChangedPaths(*root)) {
      paths.push_back((std::filesystem::path(*root) / rel).lexically_normal().string());
    }
    return paths;
  };
  delegates.committedText = [](const std::string &path) -> std::optional<std::string> {
    std::optional<std::string> root = GitService::DetectRepo(std::filesystem::path(path).parent_path().string());
    if (!root) return std::nullopt;
    std::error_code ec;
    std::string rel = std::filesystem::relative(path, *root, ec).generic_string();
    if (ec || rel.empty() || rel.starts_with("..")) return std::nullopt;
    return GitService::GetCommittedFile(*root, rel);
  };
}
