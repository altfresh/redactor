# Git (Source Control)

A Source Control panel for the project's Git repository. The header shows the
branch with its ahead/behind counts (or "(no upstream)"). Sync buttons are
Fetch, Pull and Push (Push shows the number of unpushed commits; a branch
without an upstream is pushed to origin with -u).

Changes: changed files with stage/unstage, discard (click ✕ twice, for staged
and unstaged files alike) and diff. Merge conflicts are listed separately (click
one to open it at its first conflict, then stage it). Commit, and Stage All /
Unstage All.

Branches: switch, create, and Log on any branch to see its history.

History: recent commits with author and relative date (click one to see its
diff), a ref field (branch, tag or ref) with Go/Reset, and Load more. Below
them, "History for <file>" lists the last 20 commits that touched the active
editor's file (click one to see that file's diff in that commit). The section
follows the active file when the panel re-renders (a click in it, or switching
to History); it is hidden when no file is open.

Stashes: stash with an optional message, pop, drop, with each stash's date.

Outside a repository the panel only says "Not a git repository" (↻ retries), and in a window with no folder open, "No folder is open": git only works in the open folder.

It ships with Redactor, so it is trusted to use `git.um` without a consent
prompt (see `GitWiring.cpp`). Ignored files are not listed. Status loads when the
panel first opens; ↻ reloads it. The panel also reloads itself when the
repository's branch, ahead/behind or changed files move on (a save, a commit in
the terminal).

Commands (Action Menu): Git: Refresh Status, Stage All, Unstage All, Commit,
Fetch, Pull, Push, Stash, Pop Latest Stash, Revert Current File Changes (asks
for confirmation first).
