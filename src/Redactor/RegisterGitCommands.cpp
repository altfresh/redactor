#pragma once
#include "RegisterBuiltinCommands.hpp"
#include "RedactorApp.hpp"
#include "RedactorWindow.hpp"
#include "Redactor_Views.hpp"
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
      if (!SelectGitPanel(*ctx.window)) return false;
      ctx.window->layout.show_sidebar = true;
      ctx.window->layout.show_sidebar_panel = true;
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
    .id = "editor.action.viewDiff",
    .title = "View File Diff (Changes vs Disk)",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.Editor();
      if (editor) OpenDiskDiff(*ctx.window, *editor);
      return true;
    }
  });

  // Uncommitted-change hunks vs the git baseline (what the gutter marks),
  // acting on the active editor. Distinct from the merge.* commands below, which
  // resolve merge-conflict / review hunks.
  reg.Register({
    .id = "git.revertHunk",
    .title = "Revert Hunk at Cursor",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->RevertGitHunkAtCursor();
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->IsEditable() && editor->HasGitChanges();
    },
    // A find / REPL / picker field typing must not revert in the editor behind it.
    .when = [](const CommandContext &ctx) { return !ctx.window->TextFieldHasKeys(); },
  });

  reg.Register({
    .id = "git.nextChange",
    .title = "Next Changed Hunk",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->JumpToGitHunk(true);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->HasGitChanges();
    },
    .when = [](const CommandContext &ctx) { return !ctx.window->TextFieldHasKeys(); },
  });

  reg.Register({
    .id = "git.previousChange",
    .title = "Previous Changed Hunk",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->JumpToGitHunk(false);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->HasGitChanges();
    },
    .when = [](const CommandContext &ctx) { return !ctx.window->TextFieldHasKeys(); },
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
      auto *editor = ctx.Editor();
      return editor && editor->ResolveHunkAtCursor(HunkChoice::CURRENT);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && !editor->Hunks().empty();
    },
    // A find, REPL or picker field typing must not move or resolve hunks in the editor behind it.
    .when = [](const CommandContext &ctx) { return !ctx.window->TextFieldHasKeys(); },
  });

  reg.Register({
    .id = "merge.acceptIncoming",
    .title = "Accept Incoming Change",
    .category = "Git",
    .default_shortcut = "Ctrl+Alt+2",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->ResolveHunkAtCursor(HunkChoice::INCOMING);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && !editor->Hunks().empty();
    },
    // A find, REPL or picker field typing must not move or resolve hunks in the editor behind it.
    .when = [](const CommandContext &ctx) { return !ctx.window->TextFieldHasKeys(); },
  });

  reg.Register({
    .id = "merge.acceptBoth",
    .title = "Accept Both Changes",
    .category = "Git",
    .default_shortcut = "Ctrl+Alt+3",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->ResolveHunkAtCursor(HunkChoice::BOTH);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && !editor->Hunks().empty();
    },
    // A find, REPL or picker field typing must not move or resolve hunks in the editor behind it.
    .when = [](const CommandContext &ctx) { return !ctx.window->TextFieldHasKeys(); },
  });

  reg.Register({
    .id = "merge.nextConflict",
    .title = "Next Change",
    .category = "Git",
    .default_shortcut = "F7",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->JumpToHunk(true);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && !editor->Hunks().empty();
    },
    // A find, REPL or picker field typing must not move or resolve hunks in the editor behind it.
    .when = [](const CommandContext &ctx) { return !ctx.window->TextFieldHasKeys(); },
  });

  reg.Register({
    .id = "merge.previousConflict",
    .title = "Previous Change",
    .category = "Git",
    .default_shortcut = "Shift+F7",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->JumpToHunk(false);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && !editor->Hunks().empty();
    },
    // A find, REPL or picker field typing must not move or resolve hunks in the editor behind it.
    .when = [](const CommandContext &ctx) { return !ctx.window->TextFieldHasKeys(); },
  });

  reg.Register({
    .id = "merge.openMergeEditor",
    .title = "Toggle 3-Pane Merge Editor",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.Editor();
      if (!editor) return false;
      if (editor->merge_view) {
        editor->CloseMergeView();
        return true;
      }
      return editor->OpenMergeView(ctx.window->app->ext_registry);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && (editor->merge_view || !editor->Hunks().empty());
    }
  });

  reg.Register({
    .id = "merge.acceptAllCurrent",
    .title = "Accept All Current Changes",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->ResolveAllHunks(HunkChoice::CURRENT);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && !editor->Hunks().empty();
    }
  });

  reg.Register({
    .id = "merge.acceptAllIncoming",
    .title = "Accept All Incoming Changes",
    .category = "Git",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->ResolveAllHunks(HunkChoice::INCOMING);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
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
      auto *editor = ctx.Editor();
      return editor && editor->review && editor->FinishReview(true);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->review && true;
    }
  });

  reg.Register({
    .id = "review.discard",
    .title = "Review: Discard Proposed Changes",
    .category = "Claude",
    .default_shortcut = "",
    .execute = [](CommandContext &ctx) {
      auto *editor = ctx.Editor();
      return editor && editor->review && editor->FinishReview(false);
    },
    .is_enabled = [](const CommandContext &ctx) {
      auto *editor = ctx.Editor();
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
