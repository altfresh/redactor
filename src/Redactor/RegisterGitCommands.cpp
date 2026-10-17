#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "TextEngine/Diff.hpp"
#include "TextEngine/DiffVis.hpp"
#include "Basics/FS.hpp"

void RegisterGitCommands(RedactorApp &app)
{
  auto &reg = app.commands;

  // 3. Git & Search Commands
  reg.Register({
    .id = "git.openSidebar",
    .title = "Open Source Control Sidebar",
    .category = "Git",
    .default_shortcut = "Ctrl+Shift+G",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::GIT;
      return true;
    }
  });

  reg.Register({
    .id = "pr.openSidebar",
    .title = "Open Pull Requests Sidebar",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::PULLS;
      return true;
    }
  });

  reg.Register({
    .id = "git.stageAll",
    .title = "Stage All Changes",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      std::string search_dir = GetProjectRoot(*ctx.window);
      auto repo = GitService::DetectRepo(search_dir);
      if (repo.has_value()) {
        GitService::StageAll(*repo);
        ctx.window->RefreshGitInfo(*repo, true);
      }
      return true;
    }
  });

  reg.Register({
    .id = "git.revertCurrentFile",
    .title = "Revert Current File Changes",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      if (!editor || !editor->file_target.is_file || editor->file_target.filename.empty() || editor->is_diff) {
        return false;
      }
      // The file's own repo first: the project may be a different one (or none),
      // and a path relative to the wrong repo points outside it.
      auto repo = GitService::DetectRepo(std::filesystem::path(editor->file_target.filename).parent_path().string());
      if (!repo.has_value()) {
        repo = GitService::DetectRepo(GetProjectRoot(*ctx.window));
      }
      if (repo.has_value()) {
        std::error_code ec;
        std::filesystem::path file_abs = std::filesystem::absolute(editor->file_target.filename, ec);
        std::filesystem::path repo_abs = std::filesystem::absolute(*repo, ec);
        std::filesystem::path rel = std::filesystem::relative(file_abs, repo_abs, ec);
        if (!rel.empty() && GitService::RevertFile(*repo, rel.string())) {
          editor->ReloadFromFile();
          ctx.window->RefreshGitInfo(*repo, true, true);
          return true;
        }
      }
      return false;
    }
  });

  reg.Register({
    .id = "git.fetch",
    .title = "Git: Fetch",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (ctx.window) {
        ctx.window->AsyncGitFetch();
        return true;
      }
      return false;
    }
  });

  reg.Register({
    .id = "git.pull",
    .title = "Git: Pull",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (ctx.window) {
        ctx.window->AsyncGitPull();
        return true;
      }
      return false;
    }
  });

  reg.Register({
    .id = "git.push",
    .title = "Git: Push",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (ctx.window) {
        ctx.window->AsyncGitPush();
        return true;
      }
      return false;
    }
  });

  reg.Register({
    .id = "git.stash",
    .title = "Git: Stash Changes",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (ctx.window) {
        ctx.window->GitStash();
        return true;
      }
      return false;
    }
  });

  reg.Register({
    .id = "git.stashPop",
    .title = "Git: Pop Latest Stash",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      if (ctx.window) {
        ctx.window->GitStashPop();
        return true;
      }
      return false;
    }
  });

  reg.Register({
    .id = "editor.action.viewDiff",
    .title = "View File Diff (Changes vs Disk)",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      if (editor) OpenDiskDiff(*ctx.window, *editor);
      return true;
    }
  });

  // Resolving hunks — merge conflicts, or the changes in a review tab — at
  // the cursor in the active editor (see Editor::ResolveHunkAtCursor). For a
  // review, "current" is the original and "incoming" Claude's proposal. The
  // ids keep their merge.* names so existing keybindings still apply.
  reg.Register({
    .id = "merge.acceptCurrent",
    .title = "Accept Current Change",
    .category = "Git",
    .default_shortcut = "Ctrl+Alt+1",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->ResolveHunkAtCursor(HunkChoice::CURRENT);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.acceptIncoming",
    .title = "Accept Incoming Change",
    .category = "Git",
    .default_shortcut = "Ctrl+Alt+2",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->ResolveHunkAtCursor(HunkChoice::INCOMING);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.acceptBoth",
    .title = "Accept Both Changes",
    .category = "Git",
    .default_shortcut = "Ctrl+Alt+3",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->ResolveHunkAtCursor(HunkChoice::BOTH);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.nextConflict",
    .title = "Next Change",
    .category = "Git",
    .default_shortcut = "F7",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->JumpToHunk(true);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.previousConflict",
    .title = "Previous Change",
    .category = "Git",
    .default_shortcut = "Shift+F7",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->JumpToHunk(false);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.openMergeEditor",
    .title = "Toggle 3-Pane Merge Editor",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      if (!editor) return false;
      if (editor->merge_view) {
        editor->CloseMergeView();
        return true;
      }
      return editor->OpenMergeView(ctx.window->app->ext_registry);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && (editor->merge_view || !editor->Hunks().empty());
    }
  });

  reg.Register({
    .id = "merge.acceptAllCurrent",
    .title = "Accept All Current Changes",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->ResolveAllHunks(HunkChoice::CURRENT);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.acceptAllIncoming",
    .title = "Accept All Incoming Changes",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->ResolveAllHunks(HunkChoice::INCOMING);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && !editor->Hunks().empty();
    }
  });

  // Finishing a review tab (Claude's openDiff) — see Editor::StartReview.
  reg.Register({
    .id = "review.save",
    .title = "Review: Accept Remaining and Save",
    .category = "Claude",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->review && editor->FinishReview(true);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->review && true;
    }
  });

  reg.Register({
    .id = "review.discard",
    .title = "Review: Discard Proposed Changes",
    .category = "Claude",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->review && editor->FinishReview(false);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.window->GetEditor();
      return editor && editor->review && true;
    }
  });

  reg.Register({
    .id = "workbench.action.searchInFiles",
    .title = "Search in Files",
    .category = "Search",
    .default_shortcut = "Ctrl+Shift+F",
    .execute = [](CommandContext &ctx) {
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
      ctx.window->sidebar_view = SidebarViewKind::SEARCH;
      ctx.window->search_view.query_input.focused = true;
      ctx.window->search_view.path_input.focused = false;
      if (ctx.window->search_view.path_input.buf.empty()) {
        ctx.window->search_view.path_input.buf = GetProjectRoot(*ctx.window);
      }
      return true;
    }
  });

  RegisterAgentCommands(app);

}
