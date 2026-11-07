#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Ext/UmkaHostApi.hpp"
#include "Ext/SqliteHostApi.hpp"
#include "Basics/Paths.hpp"

// github.um (see Ext/GithubHost.hpp): what a plugin that asked for GitHub needs
// from the app, and how the user is asked.
void WireGithubHost(RedactorApp &app) {
    app.ext_host.github.config = &app.config.pr;
    app.ext_host.github.pool = &app.job_pool;
    app.ext_host.github.cwd_of = [](void *w) -> std::string {
        RedactorWindow *window = (RedactorWindow *)w;
        if (window && window->file_tree.has_value() && window->file_tree->GetRoot()) {
            return window->file_tree->GetRoot()->path.string();
        }
        return ".";
    };
    // Tasks and SQLite ask the user at first use, in one prompt. The bundled plugins that need
    // them (the SQLite workbench, the Umka course) ship with Redactor, so they aren't asked.
    app.ext_host.consent.trusted = {"sqlite", "umka-lessons"};
    app.ext_host.consent.ask = [&app](void *w, const std::string &plugin, Capability cap) {
        RedactorWindow *window = (RedactorWindow *)w;
        if (!window) { // nowhere to ask: that's a no
            app.ext_host.AnswerConsent(plugin, cap, false);
            return;
        }
        window->capability_consents.push_back({plugin, cap});
        window->popup_nav.selected = 1; // Deny
    };
    app.ext_host.tasks.consent = &app.ext_host.consent;
    SqliteHostApi::consent = &app.ext_host.consent;
    app.ext_host.tasks.pool = &app.job_pool;
    app.ext_host.tasks.umka_cli = Paths::BundledTool("umka");
    app.ext_host.tasks.cwd_of = app.ext_host.github.cwd_of;
    // workspace::openFolder: the window opens it as its project, as Open Folder does.
    ScriptHost::SetOpenFolderFn([](RedactorWindow *window, const std::string &path) {
        if (window) window->open_file_que.Send({(U8 *)path.data(), path.size()});
    });
    // storage.um keeps a plugin's files in the project folder too.
    ScriptHost::SetProjectRootFn([](RedactorWindow *window) -> std::string {
        if (window && window->file_tree.has_value() && window->file_tree->GetRoot()) {
            return window->file_tree->GetRoot()->path.string();
        }
        return "";
    });
    app.ext_host.github.ask_consent = [&app](void *w, const std::string &plugin) {
        RedactorWindow *window = (RedactorWindow *)w;
        if (!window) { // nowhere to ask: that's a no
            app.ext_host.github.Answer(plugin, false);
            return;
        }
        window->github_consent.open = true;
        window->github_consent.plugin = plugin;
        window->popup_nav.selected = 1; // Deny
    };
}
