#include "GitWiring.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"

// git.um (see Ext/GitHost.hpp): what a plugin that asked for Git needs
// from the app, and how the user is asked.
void WireGitHost(RedactorApp &app)
{
  // The Source Control panel ships with Redactor, so it isn't asked about.
  app.ext_host.git.trusted_plugins = {"git"};
  app.ext_host.git.pool = &app.job_pool;
  app.ext_host.git.cwd_of = [](void *w) -> std::string {
    RedactorWindow *window = (RedactorWindow *)w;
    if (window && window->file_tree.has_value() && window->file_tree->GetRoot()) {
      return window->file_tree->GetRoot()->path.string();
    }
    return ".";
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
