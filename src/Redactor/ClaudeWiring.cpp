#include "RedactorApp.hpp"
#include "LSP/JsonWriter.hpp"
#include "RedactorWindow.hpp"
#include "ClaudeBridge.hpp"
#include "PrService.hpp"
#include "TextEngine/Editor.hpp"
#include "Basics/FS.hpp"
#include "cJSON.h"
#include <filesystem>
#include <string>

static std::string _cJSON_PrintUnformatted_And_Free(cJSON *root) {
    std::string res = JsonPrint(root).value_or("");
    cJSON_Delete(root);
    return res;
}

static bool _SamePath(const std::string &a, const std::string &b) {
    std::error_code ec;
    auto norm = [&](const std::string &p) { return std::filesystem::absolute(p, ec).lexically_normal(); };
    return a == b || norm(a) == norm(b);
}

static Editor *_FindReview(RedactorApp &app, const std::string &tab_name) {
    for (auto &ed : app.editor_controller.editors) {
        if (ed->review && !ed->review->finished && ed->review->tab_name == tab_name) return ed.get();
    }
    return nullptr;
}

// What a worker thread reads; the callbacks hold this and never the app.
struct ClaudePrJob {
    PrError error;
    PrRepo repo;
    std::vector<PrInfo> prs;
    U64 read_ms = 0;
};

// Reads the PRs of the workspace on the job pool; `done` runs on the main thread.
static void _ClaudeReadPrs(RedactorApp &app, std::function<void(const ClaudePrJob &)> done) {
    RefCnt<ClaudePrJob> job = RefCnt<ClaudePrJob>::Make();
    PrConfig cfg = app.config.pr;
    std::string cwd = app.claude_bridge.workspace_dir.empty() ? "." : app.claude_bridge.workspace_dir;
    app.job_pool.Enqueue([job, cfg, cwd]() {
        job->error = PrReadWithGh(cfg, cwd, job->repo, job->prs);
        job->read_ms = PrNowMs();
    }, [job, done]() { done(*job); });
}

void WireClaudeBridge(RedactorApp &app) {
    app.claude_bridge.delegates.getPullRequests = [&app](ClaudeToolReply reply) {
        _ClaudeReadPrs(app, [reply](const ClaudePrJob &job) {
            if (job.error) {
                reply({PrErrorJson(job.error)});
                return;
            }
            reply({PrStacksJson(job.repo, BuildStacks(job.prs, job.repo.default_branch), (PrNowMs() - job.read_ms) / 1000)});
        });
    };

    app.claude_bridge.delegates.planPrMerge = [&app](int upto, ClaudeToolReply reply) {
        PrConfig cfg = app.config.pr;
        _ClaudeReadPrs(app, [reply, upto, cfg](const ClaudePrJob &job) {
            if (job.error) {
                reply({PrErrorJson(job.error)});
                return;
            }
            PrStacks stacks = BuildStacks(job.prs, job.repo.default_branch);
            for (const PrStack &stack : stacks.stacks) {
                for (const PrInfo &pr : stack.prs) {
                    if (pr.number == upto) {
                        reply({PrPlanJson(PlanMerge(stack, upto, job.repo.name, cfg.merge_method, cfg.gh_path))});
                        return;
                    }
                }
            }
            reply({"{\"success\":false,\"message\":\"That pull request is not in a stack\"}"});
        });
    };

    app.claude_bridge.delegates.getCurrentSelection = [&app]() -> std::string {
        ClaudeSelectionInfo sel;
        if (!app.windows.empty()) sel = GetClaudeSelectionInfo(*app.windows[0]);
        if (!sel.has_file) {
            return "{\"success\":false,\"message\":\"No active editor found\"}";
        }
        cJSON *root = ClaudeBridge::SelectionToJson(sel.file, sel.start_line, sel.start_col,
                                                    sel.end_line, sel.end_col, sel.text);
        cJSON_AddBoolToObject(root, "success", true);
        return _cJSON_PrintUnformatted_And_Free(root);
    };

    app.claude_bridge.delegates.getOpenEditors = [&app]() -> std::string {
        cJSON *root = cJSON_CreateObject();
        cJSON *arr = cJSON_CreateArray();
        if (!app.windows.empty()) {
            // just iterate docks and find files
            for (auto *leaf : app.windows[0]->dock.GetAllLeaves()) {
                if (leaf->editor_index >= 0) {
                    if (Editor *ed = app.editor_controller.GetEditorAt(leaf->editor_index)) {
                        cJSON_AddItemToArray(arr, cJSON_CreateString(ed->file_target.filename.c_str()));
                    }
                }
            }
        }
        cJSON_AddItemToObject(root, "editors", arr);
        return _cJSON_PrintUnformatted_And_Free(root);
    };

    app.claude_bridge.delegates.getWorkspaceFolders = [&app]() -> std::string {
        cJSON *root = cJSON_CreateObject();
        cJSON *arr = cJSON_CreateArray();
        cJSON_AddItemToArray(arr, cJSON_CreateString(app.claude_bridge.workspace_dir.c_str()));
        cJSON_AddItemToObject(root, "folders", arr);
        return _cJSON_PrintUnformatted_And_Free(root);
    };

    // Result shape the CLI parses after every edit: a JSON array of
    // {uri, diagnostics:[{message, severity, range}]}, one entry per file.
    app.claude_bridge.delegates.getDiagnostics = [&app](const std::string &uri_filter) -> std::string {
        static const char *kSeverity[] = {"Error", "Error", "Warning", "Info", "Hint"};
        std::string filter_path;
        if (!uri_filter.empty()) {
            filter_path = uri_filter.rfind("file://", 0) == 0 ? UriToPath(uri_filter) : uri_filter;
            std::error_code ec;
            auto abs = std::filesystem::absolute(filter_path, ec);
            if (!ec) filter_path = abs.lexically_normal().string();
        }

        cJSON *root = cJSON_CreateArray();
        if (app.lsp_service) {
            for (const auto &client : app.lsp_service->_clients) {
                for (const auto &[uri, diags] : client.second->diagnostics_by_uri) {
                    if (!diags) continue;
                    std::string path = UriToPath(uri);
                    if (!filter_path.empty() && path != filter_path) continue;

                    cJSON *file = cJSON_CreateObject();
                    cJSON_AddStringToObject(file, "uri", ("file://" + path).c_str());
                    cJSON *arr = cJSON_CreateArray();
                    for (const auto &d : *diags) {
                        cJSON *diag = cJSON_CreateObject();
                        cJSON_AddStringToObject(diag, "message", d.msg.c_str());
                        int sev = (d.severity >= 1 && d.severity <= 4) ? d.severity : 1;
                        cJSON_AddStringToObject(diag, "severity", kSeverity[sev]);
                        cJSON *range = cJSON_CreateObject();
                        cJSON *start = cJSON_CreateObject();
                        cJSON_AddNumberToObject(start, "line", (double)d.line_start);
                        cJSON_AddNumberToObject(start, "character", (double)d.col_start);
                        cJSON_AddItemToObject(range, "start", start);
                        cJSON *end = cJSON_CreateObject();
                        cJSON_AddNumberToObject(end, "line", (double)d.line_end);
                        cJSON_AddNumberToObject(end, "character", (double)d.col_end);
                        cJSON_AddItemToObject(range, "end", end);
                        cJSON_AddItemToObject(diag, "range", range);
                        cJSON_AddItemToArray(arr, diag);
                    }
                    cJSON_AddItemToObject(file, "diagnostics", arr);
                    cJSON_AddItemToArray(root, file);
                }
            }
        }
        return _cJSON_PrintUnformatted_And_Free(root);
    };

    app.claude_bridge.delegates.openFile = [&app](const std::string &path, int line, int col) -> std::string {
        cJSON *root = cJSON_CreateObject();
        if (app.windows.empty()) {
            cJSON_AddBoolToObject(root, "success", false);
            cJSON_AddStringToObject(root, "error", "No active window");
            return _cJSON_PrintUnformatted_And_Free(root);
        }
        TryOpenFile(*app.windows[0], path);
        if (Editor *ed = app.windows[0]->GetEditor()) {
            if (line > 0) {
                // MCP lines are usually 1-indexed, but redactor is 0-indexed internally
                int l = std::max(0, line - 1);
                int c = std::max(0, col - 1);
                ed->cursor_a = {l, c};
                ed->cursor_b = {l, c};
                ed->CenterScrollToCursor();
            }
        }
        cJSON_AddBoolToObject(root, "success", true);
        return _cJSON_PrintUnformatted_And_Free(root);
    };

    // Claude's proposed edit, shown as a review tab. The reply waits until the
    // user saves or discards it there, or closes the tab (= rejected).
    app.claude_bridge.delegates.openDiff = [&app](const std::string &old_path, const std::string &new_path,
                                                  const std::string &new_contents, const std::string &tab_name,
                                                  ClaudeToolReply reply) {
        if (app.windows.empty() || !app.lsp_service) {
            reply({"DIFF_REJECTED"});
            return;
        }
        // Asking again for the same tab supersedes the old review.
        if (Editor *old = _FindReview(app, tab_name)) CloseEditorEverywhere(app, old);

        RedactorWindow &window = *app.windows[0];
        std::string original = FS::ReadRawFileString(old_path).value_or("");
        auto ed = Box<Editor>::Make(*app.lsp_service, app.hl, window.res.pack, app.ext_registry);
        ed->StartReview(new_path, tab_name, app.ext_registry.FindByPath(new_path), original, new_contents);
        ed->review->on_finish = [&app, reply, path = new_path](ReviewOutcome outcome, const std::string &written) {
            if (outcome != ReviewOutcome::SAVED) {
                reply({"DIFF_REJECTED"});
                return;
            }
            // Tabs showing the file pick up the new contents, or are flagged
            // if they have unsaved changes of their own.
            for (auto &other : app.editor_controller.editors) {
                if (other->file_target.is_file && _SamePath(other->file_target.filename, path)) {
                    other->CheckDisk();
                }
            }
            reply({"FILE_SAVED", written});
        };
        OpenEditorTab(window, std::move(ed));
    };

    app.claude_bridge.delegates.closeTab = [&app](const std::string &tab_name) -> std::string {
        if (Editor *ed = _FindReview(app, tab_name)) CloseEditorEverywhere(app, ed);
        return "TAB_CLOSED";
    };

    app.claude_bridge.delegates.closeAllDiffTabs = [&app]() -> std::string {
        int closed = 0;
        for (;;) {
            Editor *review = nullptr;
            for (auto &ed : app.editor_controller.editors) {
                if (ed->review) { review = ed.get(); break; }
            }
            if (!review) break;
            CloseEditorEverywhere(app, review);
            closed++;
        }
        return "CLOSED_" + std::to_string(closed) + "_DIFF_TABS";
    };

    app.claude_bridge.delegates.saveDocument = [&app](const std::string &path) -> std::string {
        cJSON *root = cJSON_CreateObject();
        cJSON_AddBoolToObject(root, "success", true);
        // find editor with this path and save it
        if (!app.windows.empty()) {
            for (auto *leaf : app.windows[0]->dock.GetAllLeaves()) {
                if (leaf->editor_index >= 0) {
                    if (Editor *ed = app.editor_controller.GetEditorAt(leaf->editor_index)) {
                        if (ed->IsFile(path)) {
                            ed->Save();
                        }
                    }
                }
            }
        }
        return _cJSON_PrintUnformatted_And_Free(root);
    };
}
