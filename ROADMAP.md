# Roadmap

This is the plan for Redactor. It lists what is being worked on now, what comes
next, and what is only an idea. Dates are not promised. Each item links to an
issue where you can comment, and each theme maps to a milestone.

To propose a change, open an issue, or open a merge request that edits this file.
Anything that changes the plan should go through a merge request, so the
discussion stays with the change.

## Now: stability

Theme milestone: **Stability**

- **Agent edits and open tabs stay in sync.** [#1](https://gitlab.com/vrzala.matej/redactor/-/issues/1) Agents write to disk directly. Open
  tabs that have unsaved changes should be warned, not silently overwritten.
- **Agent panel can be switched off.** [#2](https://gitlab.com/vrzala.matej/redactor/-/issues/2) An `agent_enabled` setting turns the panel
  on or off at runtime, so people who don't use it are not affected by its code.
- **Pinned agent adapter.** [#3](https://gitlab.com/vrzala.matej/redactor/-/issues/3) The Claude Code adapter is pinned to a known version,
  so a breaking upstream release can't break the panel without a deliberate update.
- **Real-agent contract test.** [#4](https://gitlab.com/vrzala.matej/redactor/-/issues/4) An opt-in test runs against a real agent to catch
  protocol drift. It is not run by default.
- **Tests for the UI.** [#5](https://gitlab.com/vrzala.matej/redactor/-/issues/5) The agent panel and editing paths have fewer tests than
  the core. Coverage is growing; the gaps are listed in the issues.
- **Build coverage on every platform.** [#6](https://gitlab.com/vrzala.matej/redactor/-/issues/6) Linux is built on each change. macOS and
  Windows builds are run by hand; the goal is to run them on every change.

## Next: editing and data

Theme milestone: **Editing and data**

- **CSV table view follow-ups.** [#7](https://gitlab.com/vrzala.matej/redactor/-/issues/7) The table view is merged. Several smaller items
  were deferred and are tracked as issues.
- **SQLite explorer follow-ups.** [#8](https://gitlab.com/vrzala.matej/redactor/-/issues/8) The explorer and query pad are in; export and
  schema polish remain.
- **Finish the RAII migration.** [#9](https://gitlab.com/vrzala.matej/redactor/-/issues/9) Most of `src/` is converted. The remaining
  places (a Win32 attribute list, and a few intentional `shared_ptr` uses) are
  tracked in the issue.
- **Turn-level review of agent edits.** [#10](https://gitlab.com/vrzala.matej/redactor/-/issues/10) Review everything an agent changed in one
  turn, in one place, beyond the per-hunk accept and reject that exists today.

## Later: ideas

Theme milestone: **Later** (no dates)

- **Agent usage history.** [#11](https://gitlab.com/vrzala.matej/redactor/-/issues/11) Track token and cost use per agent over time.
- **Agent panel as an extension.** [#12](https://gitlab.com/vrzala.matej/redactor/-/issues/12) Move the panel behind a clear boundary, so it
  can be built out of the main binary.
- **Agent panel overflow menu.** [#13](https://gitlab.com/vrzala.matej/redactor/-/issues/13) Move rarely used actions into one menu to free
  space in the panel.
- **Remote editing.** [#14](https://gitlab.com/vrzala.matej/redactor/-/issues/14) A server that lets Redactor edit files on another machine.
  The draft design is in `docs/internal/server-prd.md`.
- **Plugin isolation.** [#15](https://gitlab.com/vrzala.matej/redactor/-/issues/15) Stronger separation between plugins and the editor
  process. The design is deferred.

## Not planned

- **Copying the Claude Code terminal UI into the panel.** Claude Code already
  runs in Redactor's built-in terminal, and copying its features (MCP login,
  profiles, voice input) would duplicate it.
