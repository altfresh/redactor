# Refactoring Roadmap

Where the core is heading, and in what order. Written 2026-10-30 from a scouting pass over `src/`
and the first batch of changes it led to (#491-#508). The product plan is in `ROADMAP.md`; this
file is about the code's shape.

Sizes: S is under 150 changed lines, M under 500, L more. Each stage is meant to be one
behaviour-preserving PR unless it says otherwise.

## Target shape

- **Layers are a ratchet.** `tests/test_layering.cpp` has no allowed upward includes left (#499).
  New seams go in the lowest layer that can hold them.
- **One implementation per mechanism.** The most common smell was copy-paste that drifted: Lua vs
  Umka bindings, three host queues, four plugin activation paths, four picker key handlers, three
  trims. The drift caused real bugs (below). Share first; change behaviour in a separate commit.
- **Big objects give state to small owned types.** Editor (about 100 public members), RedactorWindow
  (about 120 members) and AgentView (which takes `RedactorWindow&` everywhere) shrink by moving
  cohesive state into types like `GhostText` or `AgentHost`, not by adding interfaces for their own sake.
- **Every boundary has a test that fails when it erodes:** layering, the server/client route parity
  test (#498), the real process runner grep, and (planned) a config key round-trip.

## Bugs found

Fixed:
- Lua `tasks.execute` with `timeout_ms = 0` ran with no deadline and no 10-minute cap. (#491)
- `TaskHost::Reload` was never called and Lua reloads skipped GitHub, so a reloaded script could get
  its old version's answers. Reloads also dropped manifest config defaults. (#500)
- A plugin whose script failed to load showed as enabled, with dead commands in the palette. (#501)
- A WASM plugin that failed at load got no command bindings or panels after a good reload, and a
  failed WASM reload unloaded the running module (script plugins keep theirs). Both fell out of
  one activation path.
- DAP refusals were only logged; `variables` responses passed the request seq as the
  `variablesReference`. (#495)
- `keymap_preset` was never saved: after a restart Settings showed "standard" over vim bindings. (#496)
- Save didn't escape line breaks: a saved multi-line agent template left a redactor.toml that failed
  to parse, dropping every user setting. `editor.file_exclude` was neither loaded nor saved.
- `Config::Validate()` had no caller outside tests, and let NaN through. The app now clamps the
  loaded settings (`Config::ClampToValid`) and warns in the log and a toast.
- F9 in the find box or DAP REPL set a breakpoint on the editor line behind it. (#494)
- F7, Shift+F7 and Ctrl+Alt+1/2/3 moved through or resolved merge hunks behind a focused field. (#518)
- The shortcut audit's other leaks behind a focused field: Alt+Left/Right went back or forward in the
  editor, Ctrl+Enter ran the SQLite query, and plugin shortcuts (Ctrl+/ comment toggle, Ctrl+Shift+U
  and Ctrl+Alt+L case transform, Ctrl+Enter `sqlite.runQuery`) changed the editor's text; Ctrl+Shift+U
  did that from the terminal too. (#525)
- Text fields didn't keep the keys they don't use: Ctrl+L (or Ctrl+Alt+L) with the find box open still
  reached the editor behind it. The `InputLayer` table's last layer takes them.
- `std::tolower` on a signed `char` in the picker matchers (UB for bytes >= 0x80). (#493)
- The LSP and ACP clients had no request timeouts: a hung server kept pending entries forever.
  Requests now have per-method deadlines and come back once as `timed_out`. (Track 6)

Open:
- A sequence prefix (Ctrl+K; vim's Ctrl+W; emacs's Ctrl+X) is taken by `Keymap::Feed` before any
  `when` runs, so in a field handled after the shortcuts (REPL, agent prompt, outline filter) the
  prefix never reaches it: emacs's Ctrl+X doesn't cut there.
- `DapService` puts every variables response into one flat list, so nested variables can't be shown.
- Tests that fail now and then under full-suite load and pass alone:
  `test_whitespace_and_guides_together`, `test_app_connect_frames_read_local_project`,
  `test_app_editor_commands_ghost_text`.

## Decisions needed

1. **StrBuf vs AGENTS.md.** StrBuf allocates with `malloc` (rule 3 bans it), yet rule 5 names it the
   type to migrate to. Either give StrBuf RAII chunk storage, or change rule 5. A rule that matches
   the code today: `std::string` for owned text, `TempStringBuf` for short local strings, `StrBuf`
   for many views that must stay valid in one scope.
2. **One core library.** Building `REDACTOR_CORE_SOURCES` once would save a full core compile per
   clean build, but unit_tests' `-UNDEBUG` would then turn on 23 asserts in the release app.
3. **Plugin capabilities.** Resolved: tasks and SQLite plugins get the consent prompt git and GitHub
   plugins get, and WASM plugins are held to their manifest (`"editor"` for the `editor_*` imports,
   `"ui"` for `ui_*` and toasts; a call without it is denied and logged).
4. **SQLite twice.** Partly done: the unused C++ `SqlExtension` (and its test block) is removed.
   `extensions/sqlite` stays: the native `workbench.action.sqlite.*` commands and the SQLite panel are
   thin wrappers that call into its Umka script (`sqlite.newQuery`, `sqlite.runQuery`, panel
   `onPanelEvent`), so removing it needs those rewritten in C++ first.
5. **Validate on load.** For now: keep the file, clamp out-of-range values (unknown choices to the
   default), warn in the log and a toast. Rejecting the whole file is the alternative.
6. **Script argument strictness.** Lua raises on a missing or wrong-typed git argument; Umka passes
   `""` or 0 through. Neither checks `max_count` (0 or less reaches `git log -n`). The shared host
   layer needs one rule.

## Tracks

### 1. Script host (Lua, Umka, WASM)
About 130 of the 287 binding functions were parallel copies, and the shared core is the
`ScriptHost` namespace (`src/Ext/ScriptHost.hpp`); `UmkaHostApi` keeps only the Umka module
registrations.
- Done: shared task request builder (#491), shared git request builders (#492), shared git and
  GitHub payload parsers (`ParseGit*Text`, `ParseGithub*Text`), which Umka and JS now have too.
- Done: the shared statics moved out of `UmkaHostApi` into `ScriptHost`; Lua, QuickJS and WASM no
  longer include the Umka binding header. The definitions still sit in `UmkaHostApi.cpp`.
- Next: move those definitions into their own `ScriptHost.cpp`. S.
- Then: route WASM's editor and UI hosts through the same layer, with the manifest gate
  (decision 3). M.

### 2. Extension lifecycle
- Done: one reload path for the hosts (#500), failed-load handling (#501), `AsyncHostQueue` (#502).
  One `ExtHost::ActivatePlugin(ext, reload)` for load and reload; the WASM, Umka, Lua and
  JavaScript branches in `Extension.cpp` are rows of a `PluginRuntime` table (extension, label,
  start function returning an entry caller).
- Done: a `Capability` enum parsed once in `ParseManifest` (`Ext/Capability.hpp`); every host asks
  `runner.Has(Capability::X)`. Tasks and SQLite use the shared `ConsentGate`; WASM imports are gated
  by the manifest (decision 3).
- Next: move Git and GitHub's own grant maps and consent popups onto `ConsentGate` too, so there is
  one prompt path. S-M.
- Then: settle SQLite (decision 4). S.

### 3. Editor
- Done: `DebouncedRequest` and `DiskSync.cpp` (#503), image view as a nullable `Box` (#504), table
  flags split into `CanShowTable` and `IsTableShown` (#505), `GhostText` (#506).
- Done: a `ContentView` base; table, image and hex are one `Box<ContentView> content_view` with
  virtual `Draw`/`Event`, and `HasTextContent()` replaces the `!IsImage() && !IsHex()` gates. The
  merge view stays an overlay slot; the diff view is a text mode, not a content view.
- Done in part: the 12 `is_diff || read_only` gates use `IsEditable()`. Left: the `is_diff`-only
  gates (file, LSP, gutter, hunk) and the diff-segment provider. M.
- Then: review and hunk code into `ReviewEditor.cpp`; split `Editor::Event` by input domain. M each.
- Later: a `VimHost` seam; VimEngine has about 300 direct `editor.` uses. L.

### 4. App shell and input
- Done: `FuzzyMatch` and `HandlePickerNavKey` (#493), the F9 gate and input tests (#494).
- Done: the `when` gate audit of every shortcut-bound command, all presets and the bundled plugins'
  (#518 for the merge keys, then #525), pinned by
  `test_app_editor_commands_gated_keys_with_field_focused`.
- Done: an ordered `InputLayer` table (`RedactorWindow::InputLayers()`) over the `Handle*`
  functions; the window and mouse pre-passes stay in `Event`, the AI edit block is a modal and a
  prompt layer. A last layer takes the keys a focused field didn't use, so they no longer reach the
  editor behind it. Pinned by `test_app_input_layers_order_and_leftover_keys`.
- Then: typed facades on `CommandContext` (`ctx.Editor()` first, 49 uses), one command group at a
  time. M per group.
- Then: the terminal-only Ctrl+Shift+T/W and Ctrl+PgUp/PgDn keys move into the command registry. S.
- Then: one `PickerState` for the per-picker state structs, and the sidebar's own fuzzy matcher
  switches to `FuzzyMatch`. S-M.
- Later: `TerminalTabs`, the git poll into `GitService`, and a find/replace controller, all out of
  RedactorWindow. M each.

### 5. Agent panel boundary
Product item: "Agent panel as an extension" in `ROADMAP.md`.
- Done: stages 1-2, `AgentHost` for files, reviews, config, session and project reads (#507, #508).
  Window and app crossings in the agent files went from about 140 to about 101.
- Stage 3: drawing and handlers take `AgentHost&` and UI handles instead of `RedactorWindow&`. M.
- Stage 4: move `MarkdownView` to UI (the one hard blocker), then the panel to `src/Agent` at
  layer 4. M.
- Stage 5: a read-only ACP snapshot per frame instead of reading `AcpClient` state directly. M.

### 6. Protocol transport
JsonRpc is already shared by LSP, DAP and ACP, but it lives in `src/LSP`.
- Done: DAP error reporting and response correlation (#495).
- Done: request deadlines. JsonRpc's pending-request table (`ids`) holds each request's deadline,
  set from the client's `timeout_for` policy when the request is written out (not while `Lock()`
  holds it). `Recv` hands back an overdue request once, as a RESPONSE with `timed_out` and a
  `JSONRPC_REQUEST_TIMED_OUT` error, so it takes the error path; a late answer is dropped. Answers
  already in win over deadlines, and the clock is injectable for tests. Policies: LSP 30 s, none for
  `initialize`, 2 min for `workspace/executeCommand`, and a timed-out request is sent
  `$/cancelRequest`; ACP 1 min, 5 min for `initialize`/`session/new`/`session/load`, none for
  `session/prompt`. DAP talks raw and has none yet. `LspClient::requests` still keeps its own
  per-request data (owner, document version) beside the table.
- Next: move JsonRpc to a neutral layer-1 module. S-M, mechanical.
- Then: one way back to the main thread. Today there are four: MsgQue polling, AsyncJobPool
  callbacks, RemoteLspBridge's inbox, and RemoteClient's blocking `Call`. L.

### 7. Config as data
- Done: `keymap_preset` saved (#496); PrConfig moved to Services (#499).
- Next: a field table (`Key<T>` rows) that drives Load, Save and Validate, with maps and LSP arrays
  as custom rows. M.
- Done: a round-trip test over every key (`test_config.cpp`, with field-count static_asserts);
  clamp on load (decision 5).
- Then: narrow config views, so `AgentChoices` and `_WindowFonts` take sub-structs. S each.

### 8. Foundation and build
- Done: `Structures` folded into TextEngine; `SplitLinesKeepEol` and `TrimSpace` in `Basics/Text.hpp`
  (#497). RedactorServer route table with a client parity test (#498).
- Next: `JoinPath` in Basics (`Extension.cpp` joins paths by hand in 7 places); UTF-8 encode and
  decode out of `VtWindow` and `TerminalUI` into Basics. S each.
- Then: StrBuf (decision 1) and the core library (decision 2). S.
- Hygiene: fix the load-flaky tests above, and the existing warnings in
  `tests/test_basics_and_structures.cpp:526` (`poll_event`) and `tests/test_acp_client.cpp`
  (missing `AcpAttachment` initializers).
