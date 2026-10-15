# Git (Source Control)

A Source Control panel for the project's Git repository: changed files with
stage/unstage, discard (click ✕ twice) and diff, merge conflicts listed (click one to open it, then stage it)
separately, commit, branches (switch, create), recent history (click a commit to see it),
stashes, and fetch/pull/push.

It ships with Redactor, so it is trusted to use `git.um` without a consent
prompt (see `GitWiring.cpp`). Ignored files are not listed. Status loads when the
panel first opens; ↻ reloads it.

Commands (Action Menu): Git: Refresh Status, Stage All, Unstage All, Commit,
Fetch, Pull, Push, Stash, Pop Latest Stash.
