#pragma once
#include <functional>

#include "Ext/HighlightScopes.hpp"
#include "LSP/LspClient.hpp"
#include "Services/LspService.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/DocDetect.hpp"
#include "TextEngine/DiskSync.hpp"
#include "TextEngine/TxtActionLog.hpp"
#include "TextEngine/TextEngine.hpp"
#include "Gfx/Graphics.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Ext/ExtensionAPI.hpp"
#include "Ext/ExtensionRegistry.hpp"
#include "TableView.hpp"
#include "TextEngine/FoldDetector.hpp"
#include "TextEngine/HexView.hpp"
#include "TextEngine/ImageView.hpp"
#include "TextEngine/WebPageView.hpp"
#include "TextEngine/MdTableParser.hpp"
#include "TextEngine/MergeConflict.hpp"
#include "TextEngine/ReviewHunks.hpp"
#include "TextEngine/SpellChecker.hpp"
#include "Basics/Box.hpp"
#include "Basics/Lifeline.hpp"
#include "Basics/RefCnt.hpp"
#include "TextEngine/VimEngine.hpp"
#include <chrono>
#include <set>
#include <vector>
#include <stdexcept>

// A request an editor raises for the window or app to carry out. Editors are
// shared across windows, so they only queue; RedactorApp drains the queues.
struct EditorEvent {
  enum class Kind {
    Close,           // close the tab (":q")
    SplitHorizontal, // ":sp"
    SplitVertical,   // ":vsp"
    OpenFile,        // ":e path"
    CreatedFile,     // Save() wrote a file that wasn't on disk: file trees are stale
    SaveConflict,    // ":w" would overwrite someone else's version: ask first
    Saved,           // the user's Save() wrote `path`: `saved` is what it wrote
  };
  Kind kind;
  std::string path; // OpenFile, Saved
  RefCnt<const std::string> saved; // Saved: the bytes written
};

struct MergeView; // TextEngine/MergeView.hpp

struct EditorFileTarget
{
  bool is_file;
  std::string filename;
};

// The wait before an LSP request about the text, the cursor or the view is
// sent: it starts over whenever that changes, and the request goes out once
// the wait has run `delay_ms` without a change.
struct DebouncedRequest
{
  U64 revision = 0; // the buffer revision the wait is for
  U64 since = 0;    // when the wait started
  bool asked = false;

  // The key changed at `now`: the wait starts over.
  void Restart(U64 now) { since = now; asked = false; }
  // The wait is over and the request hasn't gone out yet.
  bool Due(U64 now, U64 delay_ms) const { return !asked && now - since >= delay_ms; }
};

// An LLM completion shown after the cursor, dimmed, until it's accepted or
// dismissed. Only the one asked for at `cursor` is kept: the text moves on
// with the cursor's text only as far as the app's requests say.
struct GhostText
{
  std::string text;
  BufferCurs cursor = {0, 0};   // where the suggestion was asked for and is shown
  uint64_t request_id = 0;      // the LLM request it is waiting on
  bool pending = false;         // asked for: sent once the typing debounce has passed

  // Asks for a suggestion at the next idle moment (after typing, or Ctrl+Space).
  void Ask() { pending = true; }
  // The app sends a request at `at`: the old suggestion goes, and `id` is the
  // request the answer will come back under.
  void Start(BufferCurs at, uint64_t id) { pending = false; cursor = at; text.clear(); request_id = id; }
  // Forgets the suggestion and any request it was waiting on.
  void Clear() { text.clear(); request_id = 0; }
  bool Empty() const { return text.empty(); }
  bool At(BufferCurs at) const { return at.line == cursor.line && at.column == cursor.column; }
  // A streamed piece of the answer or the whole answer, kept if the cursor is
  // still where the suggestion was asked for.
  void Add(BufferCurs at, std::string_view delta) { if (At(at)) text += delta; }
  void Set(BufferCurs at, std::string_view whole) { if (At(at)) text = whole; }
  // The next word of the suggestion (leading blanks, then a run of word
  // characters or else one other character) and what is left after it.
  auto SplitWord() const -> std::pair<std::string, std::string>;
};

// A block of the text, from the fold ranges: its header line and the lines it
// spans (inclusive), named by the header line (see Editor::ScopesAt).
struct EditorScope
{
  I32 header_line;
  I32 end_line;
  std::string label;
};

// A pinned header of sticky scroll, as drawn (window coordinates).
struct StickyHit
{
  I32 line;
  Rect rect;
};

// A piece of the breadcrumb bar: a path segment (line -1) or a block around
// the cursor (line: its header line).
struct Breadcrumb
{
  std::string label;
  I32 line;
};

struct BreadcrumbHit
{
  Breadcrumb crumb;
  Rect rect;
};

struct Editor
{
  Buffer buffer;
  BufferCurs cursor_a;
  BufferCurs cursor_b;
  std::string ime_preedit; // IME composition text shown at the caret, pre-commit
  F32 target_scroll;
  F32 target_scroll_x;
  TextView view;
  Rect rect;
  DocInfo doc_info;
  bool is_dirty;
  bool is_hovered;
  // Last window-space mouse position while hovered ({-1,-1} when not), used to
  // light up the git change strip as a revert target under the cursor.
  Vector2f hover_pos = {-1.0f, -1.0f};
  bool is_focused;
  EditorFileTarget file_target;
  // Shown in place of the text while set: a table, an image or a hexdump
  // (see ContentView). Null for a plain text editor.
  Box<ContentView> content_view;
  // The text is this tab's content: no view, or one of the buffer (a table).
  // False for an image or hex tab, which have no text to save, print or sync.
  bool HasTextContent() const { return !this->content_view || this->content_view->ShowsBuffer(); }
  // Set for tabular files (CSV, or a result table an extension opened). The
  // table is shown while content_view is a TableView; the text otherwise.
  bool can_show_table = false;
  bool CanShowTable() const { return this->can_show_table; }
  void SetCanShowTable(bool can) { this->can_show_table = can; }
  bool IsTableShown() const { return this->Table() != nullptr; }
  TableView *Table() const { return ContentViewAs<TableView>(this->content_view.get()); }
  // Makes this editor a table and shows it.
  void ShowAsTable(ResourcePack &resources);
  bool is_markdown=false; // set for .md / .markdown files
  std::vector<MdTableBlock> md_tables;
  // An image view is set for image files, whether or not the image loaded:
  // a failed load keeps the view, which shows its error.
  bool IsImage() const { return this->Image() != nullptr; }
  ImageView *Image() const { return ContentViewAs<ImageView>(this->content_view.get()); }
  // A hex view is set for a file shown as hex (one that isn't text, or any
  // file reopened as hex): read-only, with an empty buffer, no LSP and no git gutter.
  bool IsHex() const { return this->Hex() != nullptr; }
  HexView *Hex() const { return ContentViewAs<HexView>(this->content_view.get()); }
  // The same tab as hex, or back as text. False when it can't: hex needs a
  // file without unsaved changes, text a hex tab whose file is text.
  bool ReopenAsHex();
  bool ReopenAsText();
  // A web page (Browser: Open URL), shown in place of the text; not a file.
  WebPageView *Web() const { return ContentViewAs<WebPageView>(this->content_view.get()); }
  bool enable_completions=false;
  int completion_selected=0;
  bool is_dragging=false;
  // The text view's scrollbars, laid out as it's drawn. The window hides the
  // vertical one where the minimap shows; a merge view's sides have none (they
  // follow the result).
  Scrollbar vscrollbar;
  Scrollbar hscrollbar;
  bool show_vscrollbar=true;
  bool show_hscrollbar=true;
  // Where an Alt+Shift drag (box selection) started.
  BufferCurs box_anchor = {0, 0};
  bool is_selecting=false;
  bool word_wrap=false;
  bool auto_close_pairs=true;
  bool show_whitespace=false;      // faint marks over spaces and tabs
  bool show_indent_guides=false;   // a line at the left edge of each indentation level

  // Multi-cursor support
  std::vector<CursorPair> extra_cursors;

  auto GetAllCursors() const -> std::vector<CursorPair>;
  void MergeCursors();
  void CollapseToSingleCursor();

  // Vim Mode
  bool vim_mode=false;
  VimState vim_state;

  // What the editor asks of its surroundings (see EditorEvent). Raised here,
  // drained once per frame by RedactorApp::DrainEditorEvents().
  std::vector<EditorEvent> events;
  void Raise(EditorEvent::Kind kind, std::string path = {}) { this->events.push_back({kind, std::move(path), {}}); }


  // Code folding
  MaxLineWidthCache max_line_width_cache;  // kept across frames, see TextViewInfo
  WrapRowsCache wrap_rows_cache;           // likewise
  std::vector<FoldRange> fold_ranges;  // all detected foldable blocks (refreshed on edit)
  std::set<I32>          folded_lines; // set of start_lines that are currently collapsed
  // Lines with a bookmark; edits carry them along with their line's text.
  std::set<I32>          bookmarks;

  // The blocks `line` is in, outermost first: one per header line (the
  // widest fold range starting there; a lone "{" line takes the line above
  // as its header). Empty for a line out of range.
  auto ScopesAt(I32 line) const -> std::vector<EditorScope>;
  // Sticky scroll: the headers of the blocks the top of the view is inside
  // stay pinned over the text, each pushed up by its block's end.
  bool sticky_scroll = true;
  static constexpr int STICKY_SCROLL_MAX_LINES = 5;
  std::vector<StickyHit> sticky_hits; // drawn last frame, outermost first
  // Breadcrumbs: a bar above the text with the file's path under
  // project_root and the blocks around the cursor. The text starts below it.
  bool show_breadcrumbs = true;
  auto Breadcrumbs(std::string_view project_root) const -> std::vector<Breadcrumb>;
  static inline std::function<std::string(const Editor &)> project_root_for; // the app sets it
  std::vector<BreadcrumbHit> breadcrumb_hits; // drawn last frame, left to right
  // Where the text is drawn: rect, below the breadcrumb bar while it shows.
  auto TextRect() const -> Rect;
  // Draws the pinned headers and the bar over the text, and fills their hits.
  void DrawScopeBars(GfxBuilder &gfx, ResourcePack &resources);
  // A left click on the bar or a pinned header (a block's goes to its
  // header): false if (x, y) is on neither.
  bool ClickScopeBars(F32 x, F32 y);

  // Merge conflict markers (refreshed on edit, same cadence as fold_ranges),
  // and the same blocks as hunks (see HunksFromConflictBlocks).
  std::vector<ConflictBlock> conflict_blocks;
  std::vector<ReviewHunk>    conflict_hunks;

  // Review of proposed changes (Claude's openDiff): the buffer holds every
  // hunk's original and proposed lines; resolving a hunk keeps one of them.
  // Not a file editor (file_target.is_file is false); Save writes the result
  // to review->target_path instead.
  std::optional<ReviewSession> review;
  std::vector<ReviewHit> review_hits; // controls drawn last frame
  void StartReview(std::string target_path, std::string tab_name, ExtensionAPI *ext,
                   std::string_view original, std::string_view proposed);
  // save: accepts the remaining hunks and writes the file. Either way the
  // review's on_finish is told and it is marked finished (the app then closes
  // the tab, see CloseFinishedReviews).
  bool FinishReview(bool save);

  // The hunks the user can resolve here: the review's while reviewing,
  // otherwise this file's merge conflicts.
  std::vector<ReviewHunk> &Hunks() { return review ? review->hunks : conflict_hunks; }
  const std::vector<ReviewHunk> &Hunks() const { return review ? review->hunks : conflict_hunks; }
  // Replaces the hunk with the side(s) `choice` picks. The cursor variant
  // acts on the hunk containing cursor_a; both return false (no-op) when
  // there is no such hunk.
  bool ResolveHunkAt(int index, HunkChoice choice);
  bool ResolveHunkAtCursor(HunkChoice choice);
  // Moves the cursor to the start of the next/previous hunk relative to
  // cursor_a, wrapping around. Returns false if there are none.
  bool JumpToHunk(bool forward);
  bool ResolveAllHunks(HunkChoice choice);
  // Replaces lines [from, to) with `text` (whole lines, '\n'-terminated).
  void ReplaceLines(I32 from, I32 to, std::string_view text);

  // Read-only panes (the sides of a merge view): no edits and no hunk
  // controls; display_hunks only tints lines.
  bool read_only = false;
  // Whether edits apply: not a diff view and not a read-only pane. (Other
  // gates ask is_diff itself: "has no file", "no hunk review", "no LSP".)
  bool IsEditable() const { return !is_diff && !read_only; }
  std::vector<ReviewHunk> display_hunks;
  void LoadReadOnly(ExtensionAPI *ext, std::string_view display_name, std::string_view text);

  // 3-pane merge view (current | result | incoming) around this editor,
  // which is the result in the middle; see MergeView. While open, `rect` is
  // the middle pane and the view draws and handles input for the rest.
  Box<MergeView> merge_view;
  bool OpenMergeView(ExtensionRegistry &ext_registry);
  void CloseMergeView();
  // Draws just this editor's text (Draw minus any merge view around it).
  void DrawContent(GfxBuilder &gfx, ResourcePack &resources);
  // Window rect of `line` (beyond the last line: as if the lines continued).
  auto LineRect(ResourcePack &resources, I32 line) -> Rect;

  // LLM Ghost Text Completion
  GhostText ghost;
  // Watched by work this editor started (its ghost text's request) to skip
  // delivering to it once the tab is closed.
  Lifeline lifeline;
  Uint64    last_edit_time = 0;

  // Accepting inserts the text (or its next word) as one edit; false if there
  // is no suggestion.
  bool AcceptGhostText();
  bool AcceptGhostTextWord();

  // Live Git Diff Gutter Change Tracking
  RefCnt<const std::string>   git_baseline_text;
  bool                        has_git_baseline = false;
  std::string                 git_repo_root;
  std::vector<GutterDiffKind> gutter_diffs;
  bool                        gutter_diff_dirty = true;
  Uint64                      last_gutter_diff_update_time = 0;

  void RefreshGitBaseline();
  void UpdateGutterDiff();
  // Live (uncommitted) Git changes vs the baseline, as shown in the gutter.
  // These are distinct from Hunks() (merge-conflict / Claude-review hunks).
  // HasGitChanges is cheap (scans the gutter cache); the other two recompute
  // the precise hunks on demand, so call them only on a user action.
  bool HasGitChanges() const;
  // Reverts the hunk containing the cursor back to the baseline (undoable),
  // leaving the rest of the file untouched. False if the cursor isn't on one.
  bool RevertGitHunkAtCursor();
  // Moves the cursor to the next/previous uncommitted change (wraps around).
  bool JumpToGitHunk(bool forward);
  // Takes the file's text from disk as one undoable edit of only the lines
  // that differ, keeping the cursor and scroll; then the buffer is saved.
  bool ReloadFromFile();

  // Keeping in step with the file when something else writes it (an agent, a
  // terminal, git). `disk` is what the buffer last matched there: set on
  // load, save and reload (see DiskSync).
  DiskRecord disk;
  enum class DiskNotice { NONE, CHANGED, DELETED };
  DiskNotice disk_notice = DiskNotice::NONE; // shown above the text until settled
  // A text editor on a local file (not a diff, review, image or scratch tab).
  bool TracksDisk() const;
  // Looks at the file (a stat; the bytes only if that changed): a buffer
  // without unsaved changes takes a new text, one with them is left as it
  // is and flagged (disk_notice). Returns what it found.
  auto CheckDisk() -> DiskAction;
  // Whether saving now would replace a text someone else wrote that this
  // buffer never took (not for a deleted file: saving brings it back).
  bool SaveWouldOverwrite();
  // "Keep mine": the file as it is now counts as seen, so saving over it
  // doesn't ask; the buffer stays as it is.
  void KeepMine();
  // Puts `text` (the file's bytes) in the file in place of whatever is there.
  // Without unsaved changes the buffer takes it too (one undoable edit) and
  // is saved; unsaved changes are never written over: only the file gets
  // `text`, and the tab sees it as any other outside write (CheckDisk).
  // Returns false if the file couldn't be written. A tool's write (the
  // agent's): it raises no EditorEvent::Saved.
  bool ReplaceFileText(const std::string &text);

  // DAP Breakpoints & Stepping
  std::vector<int>            breakpoints;
  int                         execution_line = -1;
  std::function<void(const std::string &, const std::vector<int> &)> on_breakpoints_changed = nullptr;
  std::function<void(const std::string &)> on_document_changed = nullptr;
  std::function<void(const std::string &)> on_document_saved = nullptr;

  ExtensionAPI *extension = nullptr;
  Box<ExtensionState> ext_state;
  LspService &lsp_service;
  HighlightScopes &hl;
  Rect cursor_rect;
  std::vector<TextLine> diff_segments;
  std::vector<TextLine> plain_segments;
  // What plain_segments were built for: rebuilt when the text or color changes,
  // not on every call (several a frame).
  U64 plain_segments_revision = 0;
  Rgba plain_segments_color = 0;
  // The colored segments of every line, as the editor draws them (and the
  // minimap mirrors): the extension's highlights, the diff's, or plain text.
  auto GetHighlights() -> const std::vector<TextLine> &;
  bool is_diff=false;
  bool is_home=false;
  bool is_settings=false;
  bool is_keybindings=false;
  bool is_roadmap=false;
  bool is_extension_detail=false;
  std::string extension_name="";
  // A tab its own view draws (Home, Settings, Keybindings, an extension's
  // page): its Editor only holds the tab, so it's never laid out, edited,
  // saved, navigated to or reported as the open file.
  bool IsSpecialTab() const { return is_home || is_settings || is_keybindings || is_roadmap || is_extension_detail; }
  bool is_sql_scratch=false; // SQLite query editor tab, not a real file on disk
  // A file too big to treat as code: no syntax highlighting, folds, git
  // gutter or language server, so loading, editing and drawing it stay
  // proportional to what is on screen. Set on load when the file is over
  // large_file_threshold bytes (0: no limit) or has a line longer than
  // LONG_LINE_THRESHOLD (minified JSON, say).
  static constexpr U64 LONG_LINE_THRESHOLD = 256 * 1024;
  U64 large_file_threshold = 20ull * 1024 * 1024;  // from the settings (apply_default_settings)
  bool is_large_file = false;
  bool is_focus_request;
  TxtActionLog action_log;
  ResourcePack *res; // of the window the editor is in (see UseResources)

  std::chrono::time_point<std::chrono::system_clock> completions_debounce;

  Editor(const Editor &other) = delete;

  Editor(LspService &lsp, HighlightScopes &hl, ResourcePack &res, ExtensionRegistry &ext_registry);
  Editor(LspService &lsp, HighlightScopes &hl, ResourcePack &res, ExtensionRegistry &ext_registry, std::string_view filename, std::optional<std::string_view> contents = std::nullopt);

  ~Editor();

  // Moves the editor to the window with this pack. The pack it had goes away
  // with its own window, which may close while the editor lives on.
  void UseResources(ResourcePack &resources);

  // Who a save is for. Only a USER save raises EditorEvent::Saved: the
  // agent's writes to an open tab (TOOL) are its own changes, not the user's.
  enum class SaveBy { USER, TOOL };
  bool Save(SaveBy by = SaveBy::USER);
  // The user's save (Ctrl+S, :w): when format on save is on for this file
  // (LspService::FormatOnSave), formats it first, then Save().
  bool SaveFormatted();

  // What a save from the user (SaveFormatted) does to the text before writing
  // it; the app sets the hook, so it follows the settings and .editorconfig as
  // they change. No hook, or a save that is not the user's (an AI edit
  // applied, an extension's Save), leaves the text as it is.
  struct SaveOptions
  {
    bool trim_trailing_whitespace = false;
    bool insert_final_newline = false;
    std::optional<DocLineEndings> line_ending;  // written with these, whatever the file had
  };
  static inline std::function<SaveOptions(const Editor &)> save_options_for;
  // Called with a file's path once its document info (indentation, line
  // endings) is detected, to change it: the app applies .editorconfig here.
  static inline std::function<void(std::string_view, DocInfo &)> doc_info_override;
  // Called on every new editor, to give it the app's settings (word wrap,
  // auto-close pairs, whitespace marks, indent guides); the app sets it.
  static inline std::function<void(Editor &)> apply_default_settings;
  // Trims and ends the text as asked, as one undo step with the cursors where
  // they were (clamped to what is left of their line).
  void ApplySaveTransforms(const SaveOptions &options);
  // How long SaveFormatted waits for the language server's formatting;
  // past that, the file is saved as it is.
  static constexpr int FORMAT_ON_SAVE_TIMEOUT_MS = 750;

  LspClient *GetLSP();
  // Whether this editor has the file `path` open, however it's spelled
  // (FS::SamePath): a language server or the file tree may name it
  // differently than the tab was opened with.
  bool IsFile(std::string_view path) const;

  void Focus();
  // Highlights the text again: after the colors change (a theme switch).
  void Rehighlight();
  void AckFocus();
  void CenterScrollToCursor();
  bool center_on_layout = false; // CenterScrollToCursor asked before the first SetRect

  void Insert(std::string_view text);
  void Remove();
  void Undo();
  void Redo();
  // Clipboard and selection, as the keyboard shortcuts do them (Copy and
  // Cut take the whole line when nothing is selected).
  void Copy();
  void Cut();
  void Paste();
  void SelectAll();
  void SelectLine();
  // The text position under a point in window pixels, as a click would place it.
  auto CursorAt(ResourcePack &resources, F32 x, F32 y) -> BufferCurs;
  bool Event(SDL_Event &event, ResourcePack &resources);
  // Scrolls the text by `dy` window pixels (a touch drag), clamped like the wheel.
  void ScrollByPixels(F32 dy, ResourcePack &resources);
  void MoveCursor(I32 by_x, I32 by_y);
  // `cursor` moved `lines` lines down (up when negative), keeping the column
  // it's drawn at: with tabs, its visual column, not its character index.
  auto MoveVertically(BufferCurs cursor, I32 lines) const -> BufferCurs;
  void SetRect(Rect rect);
  void Draw(GfxBuilder &gfx, ResourcePack &resources);

  void ToggleTableView(ResourcePack &resources);
  // Shows the rendered markdown or the text, keeping the place: the preview
  // opens at the cursor's block, and the text goes to the preview's top block.
  auto GetCursorRect(ResourcePack &res) -> Rect;

  // True if window-space point (x, y) falls on the fold chevron column, i.e.
  // the dedicated gutter strip left of the line numbers. Used both to handle
  // fold-toggle clicks and to show a pointer cursor on hover. When it returns
  // true and out_line is non-null, *out_line is the (0-based) line the point
  // hit, whether or not that line actually starts a fold.
  bool HitTestFoldColumn(ResourcePack &resources, F32 x, F32 y, I32 *out_line = nullptr) const;
  // True when (x, y) is on the git change strip (the thin bar just left of the
  // text) of a line that differs from the baseline — the click target for
  // reverting that hunk. out_line gets the buffer line under the cursor.
  bool HitTestGitStrip(ResourcePack &resources, F32 x, F32 y, I32 *out_line = nullptr) const;
  auto GetCompletions() -> std::vector<std::string>;
  std::string GetWordAtCursor() const;

  bool show_hover = false;
  bool show_signature_help = false;
  int signature_help_selected = 0;

  // The language server's answers to this editor's requests, as they come
  // in (each request a newer one of its kind supersedes; see LspClient).
  std::vector<LspCompletion> lsp_completions;
  std::optional<LspHoverInfo> lsp_hover;
  std::optional<LspSignatureHelp> lsp_signature_help;
  // For the window to act on, and clear: where to go, references to list,
  // code actions to offer, a rename's edits.
  std::optional<LspDefinitionResult> lsp_goto;
  std::optional<std::vector<LspLocation>> lsp_references;
  std::optional<std::vector<LspCodeAction>> lsp_code_actions;
  // Code actions fetched proactively for the current line to decide whether to
  // show the quick-fix lightbulb. Unlike lsp_code_actions, setting this never
  // opens a menu. code_action_preview_line is the line it was fetched for.
  std::optional<std::vector<LspCodeAction>> lsp_code_action_preview;
  I32 code_action_preview_line = -1;
  std::optional<LspWorkspaceEdit> lsp_rename;
  // The pending go-to: definition, declaration, implementation and type
  // definition are separate methods but one destination, so each cancels
  // the one before.
  UZ lsp_goto_request = 0;

  void RequestDefinition();
  void RequestDeclaration();
  void RequestImplementation();
  void RequestTypeDefinition();
  void RequestHover();
  void RequestReferences();
  void RequestCodeActions();
  // Fetch code actions for the current line into lsp_code_action_preview, with
  // no menu — the frame loop uses it to light (or clear) the quick-fix bulb.
  void RequestCodeActionPreview();
  void ClearCodeActionPreview();
  // True when a quick-fix lightbulb should show on the current cursor line
  // (a non-empty preview was fetched for exactly that line).
  bool HasCodeActionLightbulb() const;
  // Hand the already-fetched preview actions to the code-action menu, as if the
  // user ran Quick Fix. Returns false when there is nothing to offer.
  bool OpenCodeActionsFromPreview();
  // True when (x, y) is on the quick-fix bulb (breakpoint column of the current
  // line) and a bulb is showing there.
  bool HitTestLightbulb(ResourcePack &resources, F32 x, F32 y) const;
  void RequestRename(const std::string &new_name);
  void RequestFormatting();
  // Formats with the language server now, waiting up to `timeout_ms` for
  // it, as one undo step. False if there was no answer in time (the
  // request is then cancelled) or no running server to ask.
  bool FormatNow(int timeout_ms);
  void RequestSignatureHelp(std::string_view trigger_char = "");

  // Other uses of the symbol under the cursor (documentHighlight), drawn
  // behind the text. Asked for once the cursor has rested on a new spot
  // for highlight_delay_ms; they stay while it moves within one of them,
  // and go with any edit or when it leaves.
  static constexpr U64 highlight_delay_ms = 250;
  std::vector<LspHighlight> lsp_highlights;
  // Called every frame the editor is drawn; `now` in milliseconds.
  void UpdateSymbolHighlights(U64 now);
  struct
  {
    BufferCurs cursor = {-1, -1};
    DebouncedRequest wait; // restarts when the cursor or text changes
  } highlight_state;

  // LSP Semantic Tokens
  static constexpr U64 semantic_tokens_delay_ms = 150;
  std::vector<LspSemanticToken> lsp_semantic_tokens;
  U64 lsp_semantic_tokens_revision = 0;
  std::vector<TextLine> semantic_highlight_lines;
  U64 semantic_highlight_revision = 0;
  bool semantic_highlight_valid = false;
  DebouncedRequest semantic_tokens_state;
  void UpdateSemanticTokens(U64 now);
  void RebuildSemanticHighlights(const std::vector<TextLine> &base_lines);

  // LSP Inlay Hints
  static constexpr U64 inlay_hints_delay_ms = 200;
  std::vector<LspInlayHint> lsp_inlay_hints;
  U64 lsp_inlay_hints_revision = 0;
  struct
  {
    DebouncedRequest wait; // restarts when the text or the visible lines change
    I64 top_line = -1;
    I64 bot_line = -1;
  } inlay_hints_state;
  void UpdateInlayHints(U64 now, I64 visible_top_line, I64 visible_bot_line);
  void ApplyTextEdits(std::vector<LspTextEdit> edits);
  // Ranged edits (in buffer positions) as one undo step; nothing when read-only.
  void ApplyEditsAsOneStep(std::vector<LspTextEdit> edits);
  void AcceptCompletion(int index);
  bool ExecuteExtensionCommand(std::string_view cmd);

  void MoveLineUp();
  void MoveLineDown();
  // The cursor's line, or the lines a selection touches: copied below (the
  // cursor goes with the copy) or above, deleted, or a new line opened beside
  // them with the indentation of the cursor's line.
  void DuplicateLines(bool below);
  void DeleteLines();
  // Joins the cursor's line with the next, or all the lines a selection
  // spans, at every cursor, as one undo step: each line break and the next
  // line's leading blanks become one space (none after a blank or before a
  // closing bracket). A cursor lands on its join; a selection keeps its text.
  void JoinLines();
  void InsertLine(bool below);
  // Indent or outdent the cursor's line, or every line a selection touches,
  // a level, wherever the cursor is in them (Tab at the cursor inserts a level
  // in the text instead).
  void IndentLines();
  void OutdentLines();
  // Moves the cursor to just outside the bracket that matches the one at the
  // cursor (after a closing one, before an opening one); false if there is none.
  bool GoToMatchingBracket();
  // Folding by the cursor: the innermost block around it that isn't folded
  // yet, the innermost folded one, or every block. A folded block never
  // keeps the cursor inside it: it moves to the block's first line.
  void FoldAtCursor();
  void UnfoldAtCursor();
  void FoldAll();
  void UnfoldAll();
  // Bookmarks: toggled per line (none past the buffer's end), or all
  // cleared. Jumping puts the cursor at the start of the next (or previous)
  // bookmarked line, wrapping around and opening a fold that hides it; false
  // if there are none.
  void ToggleBookmark(I32 line);
  void ClearBookmarks();
  bool JumpToBookmark(bool forward);

  // Spellcheck of the prose: every line of a file without a highlighter,
  // Markdown outside its code and link targets, and the comments of any other
  // file. Words are checked per frame for the lines in view (never inside an
  // edit), and kept until the text or the checker's words change.
  bool spellcheck = true;
  static inline SpellChecker *spell_checker = nullptr;  // the app's; null: no spellcheck
  // The misspellings found so far, by line then column; none while off.
  auto SpellMarks() const -> const std::vector<SpellMark> &;
  // The misspelling at `at` or touching it (`at` just after its last letter).
  auto MisspellingAt(BufferCurs at) -> std::optional<SpellMark>;
  // Selects the next/previous misspelling from cursor_a (cursor_b at its
  // start, cursor_a at its end), wrapping around and checking the lines on the
  // way that haven't been; false if there is none (the cursor stays).
  bool NextMisspelling(bool forward);
  void UpdateSpellcheck(TextViewInfo &view_info, ResourcePack &resources);
  struct
  {
    std::vector<SpellMark> marks;
    std::vector<U8> checked;       // per line: its marks are in `marks`
    U64 buffer_revision = 0;       // what `marks` were found in
    U64 words_revision = 0;        // and with
  } spell_state;

  // Diagnostics (LSP and plugin/ext-provided)
  std::vector<LspDiagnostic> plugin_diagnostics;
  mutable std::vector<LspDiagnostic> combined_diagnostics;
  void SetPluginDiagnostics(std::vector<LspDiagnostic> diags);
  void ClearPluginDiagnostics();
  const std::vector<LspDiagnostic>* GetDiagnostics() const;
  // Move the cursor to the next/previous diagnostic in this file (wrapping),
  // optionally restricting to errors. Returns false if there is nothing to go
  // to. With min_severity set, only diagnostics at least that severe count
  // (LSP severity: 1=Error, 2=Warning, 3=Info, 4=Hint).
  bool JumpToDiagnostic(bool forward, int min_severity = 4);
  // True when there is at least one diagnostic (optionally, error) to jump to.
  bool HasDiagnostics(int min_severity = 4) const;

  // Decorations (plugin/ext-provided)
  std::vector<Decoration> plugin_decorations;
  void SetPluginDecorations(std::vector<Decoration> decs);
  void ClearPluginDecorations();
  const std::vector<Decoration>* GetPluginDecorations() const;
};
