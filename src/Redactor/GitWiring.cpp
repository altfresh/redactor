#include "GitWiring.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "TextEngine/Editor.hpp"
#include <filesystem>

// git.um (see Ext/GitHost.hpp): what a plugin that asked for Git needs
// from the app, and how the user is asked.
void WireGitHost(RedactorApp &app)
{
  // The Source Control panel ships with Redactor, so it isn't asked about.
  app.ext_host.git.trusted_plugins = {"git"};
  app.ext_host.git.pool = &app.job_pool;
  // The window's open folder; none without one (git is then refused there).
  app.ext_host.git.cwd_of = [](void *w) -> std::string {
    RedactorWindow *window = (RedactorWindow *)w;
    if (window && window->file_tree.has_value() && window->file_tree->GetRoot()) {
      return window->file_tree->GetRoot()->path.string();
    }
    return "";
  };
  // Answered from the repository root the window already knows, so a panel can ask every frame.
  app.ext_host.git.active_file = [](void *w) -> std::string {
    RedactorWindow *window = (RedactorWindow *)w;
    Editor *ed = window ? window->GetEditor() : nullptr;
    if (!ed || !ed->file_target.is_file || ed->is_diff || ed->IsSpecialTab()) return "";
    const std::string &root = window->git.info.repo_root;
    if (root.empty()) return "";
    std::string rel = std::filesystem::path(ed->file_target.filename).lexically_relative(root).generic_string();
    return GitHost::IsInsideRepo(rel) ? rel : "";
  };
  app.ext_host.git.open_conflict = [](void *w, const std::string &abs_path) {
    RedactorWindow *window = (RedactorWindow *)w;
    if (!window) return;
    TryOpenFile(*window, abs_path);
    if (Editor *editor = window->GetEditor()) editor->JumpToHunk(true);
  };
  app.ext_host.git.ask_consent = [&app](void *w, const std::string &plugin) {
    RedactorWindow *window = (RedactorWindow *)w;
    if (!window) {
      app.ext_host.git.Answer(plugin, false);
      return;
    }
    window->git_consent.open = true;
    window->git_consent.plugin = plugin;
    window->popup_nav.selected = 1; // Default to Deny
  };
}
