#include "AgentHost.hpp"
#include "Acp/AcpClient.hpp"
#include "Basics/Box.hpp"
#include "Basics/FS.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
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
    error = ed->Save() ? "" : "Couldn't save " + path;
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
}
