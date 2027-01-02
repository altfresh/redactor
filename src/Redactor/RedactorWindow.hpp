#pragma once

#include "Ext/Capability.hpp"
#include "Basics/CmdBuf.hpp"
#include "Basics/Lifeline.hpp"
#include "Basics/Owned.hpp"
#include "Basics/MsgQue.hpp"
#include "Basics/Types.hpp"
#include "Gfx/Graphics.hpp"
#include "Gfx/ResourcePack.hpp"
#include "Redactor/AgentView.hpp"
#include "Redactor/AgentFeature.hpp"
#include "Redactor/Toasts.hpp"
#include "Redactor/ColorPicker.hpp"
#include "Redactor/PickerNav.hpp"
#include "Redactor/DockTree.hpp"
#include "Redactor/DropdownMenu.hpp"
#include "Redactor/FileTree.hpp"
#include "Basics/FileWatcher.hpp"
#include "Services/GitService.hpp"
#include "Redactor/HomeView.hpp"
#include "Redactor/ExtensionView.hpp"
#include "Redactor/RedactorCommon.hpp"
#include "Redactor/SearchView.hpp"
#include "Redactor/SettingsView.hpp"
#include "Redactor/KeybindingsView.hpp"
#include "Redactor/RoadmapView.hpp"
#include "Redactor/Keymap.hpp"
#include "Redactor/PrView.hpp"
#include "Redactor/ShortcutView.hpp"
#include "Redactor/SessionStorage.hpp"
#include "UI/Layout.hpp"
#include "SDL3/SDL_mouse.h"
#include "SDL3/SDL_render.h"
#include "SDL3/SDL_video.h"
#include "SDL3_ttf/SDL_ttf.h"
#include "Terminal/TerminalUI.hpp"
#include "TextEngine/Editor.hpp"
#include "A11y/A11yManager.hpp"
#include "UI/Builder.hpp"
#include "UI/DeclarativeUi.hpp"
#include "UI/Focus.hpp"
#include "UI/TextInput.hpp"
#include "Basics/Box.hpp"
#include <span>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct RedactorApp;

struct OutputSize { int w, h; };

// Per-window state - each window has its own UI, rendering, and layout
struct RedactorWindow
{
  // Back-reference to global app
  RedactorApp *app;

  // SDL resources (per-window)
  SDL_Window *sdl_window = nullptr;
  SDL_Renderer *sdl_renderer = nullptr;
  TTF_TextEngine *sdl_textengine = nullptr;

  // Rendering (per-window, tied to renderer)
  GfxRenderer gfx;
  ResLoader res;

  // UI state
  FocusManager focus;
  LayoutResult layout_result; // each frame's layout, reusing its buffers from the last one
  A11yManager a11y;           // screen-reader bridge (AT-SPI/UIA/NSAccessibility)
  std::unordered_map<U64, std::string> a11y_tooltips; // per-frame accessible-name hints by element hash
  DockTree dock;
  SidebarViewKind sidebar_view = SidebarViewKind::FILE_TREE;
  std::string plugin_panel; // "<plugin>/<panel id>" when sidebar_view is PLUGIN_PANEL
  std::vector<SidebarEntry> activity_bar; // this frame's activity bar icons (Redactor_Views_Sidebar.cpp)
  std::string last_active_document_path;
  UiArena ui_arena; // Recycled linear arena for UI elements across frames (#112)

  // Per-window tab tracking relies entirely on DockTree::tabs now

  // Views
  ShortcutView shortcut_view;
  HomeView home_view;
  SettingsView settings_view;
  KeybindingsView keybindings_view;
  RoadmapView roadmap_view;
  ExtensionView extension_view;
  SearchView search_view;
  // Agent sessions, one tab each. Never empty after the first ActiveAgentView().
  std::vector<Box<AgentView>> agent_views;
  size_t active_agent = 0;
  U64 next_agent_id = 1;
  AgentView &ActiveAgentView();
  AgentView *FindAgentView(U64 id);
  PrView pr_view;
  // Plugins asking to use Git, GitHub, tasks or SQLite for the first time this session (see ConsentGate),
  // shown one at a time, oldest first.
  struct CapabilityConsent {
    std::string plugin;
    Capability cap;
  };
  std::vector<CapabilityConsent> capability_consents;
  AiEditState ai_edit;
  // Sends ai_edit's instruction to the model; the answer fills it in (at a
  // later MainInbox drain) if this window is still open then.
  void SendAiEdit();
  // Closes the AI edit prompt, dropping the request it was waiting on.
  void DismissAiEdit();
  // Watched by work this window started (its AI edit's request), to skip
  // delivering to it once it's closed.
  Lifeline lifeline;
  // Puts the inline AI edit's proposed code in place of its range in the
  // active editor, as one undo step, and closes it.
  void AcceptAiEdit();
  MarkdownView hover_markdown; // the editor's hover popup
  Rect hover_popup_rect = {};  // where it is, in pixels; empty while it's closed
  U64 editor_tools_hash = 0;   // the editor's buttons over its text (Preview, Table View, zoom); see PutEditorArea
  Keymap keymap;
  std::unordered_map<std::string, std::string> keymap_overrides; // what `keymap` was built with
  U64 keymap_generation = (U64)-1;  // the commands' generation it was built for
  bool drop_text_input = false; // the key-down was a shortcut: not its character too
  ErrorView error_view;

  // Terminal (per-window)
  TerminalUI *terminal_ui = nullptr;
  std::vector<Box<TerminalUI>> terminals;
  size_t active_terminal_idx = 0;
  bool split_terminal = false;
  size_t split_left_idx = 0;
  size_t split_right_idx = 1;

  // File operations
  MsgQue open_file_que;
  std::optional<FileTree> file_tree;
  U64 file_tree_generation = 0; // app->files_generation when file_tree was read
  FileWatcher file_watcher;      // file_tree's folders, for changes made outside the editor
  TextInput dap_repl_input;
  TextInput dap_target_input; // path to a compiled binary, for C/C++/Rust debugging

  // Scaling
  F32 scale = 1.0;
  F32 font_scale = 1.0;
  F32 terminal_font_scale = 1.0;
  F32 pixel_ratio = 1.0;
  std::unordered_map<SidebarViewKind, F32> sidebar_zoom;

  F32 GetSidebarZoom(SidebarViewKind kind) const {
    auto it = sidebar_zoom.find(kind);
    return it != sidebar_zoom.end() ? it->second : 1.0f;
  }
  void SetSidebarZoom(SidebarViewKind kind, F32 zoom);

  // The app-wide UI scale: the Settings value, saved like a Settings edit.
  void SetUiScale(F32 ui_scale);
  F32 GetTargetZoom(std::string_view target);
  bool SetTargetZoom(std::string_view target, F32 factor);
  bool ZoomInTarget(std::string_view target);
  bool ZoomOutTarget(std::string_view target);
  bool ZoomResetTarget(std::string_view target);

  // Titlebar
  U64 titlebar_hash = 0;
  MenuBarState menu_bar;

  // Modals and menus
  struct ActionMenuState : PickerState {
    // Reused every frame: the commands matching the search (see PutActionMenu).
    std::vector<const Command *> matching;
    // The rows' labels, rebuilt only when `matching` or the registry or
    // keymap generation they were built from changes.
    struct Labels {
      bool built = false;
      U64 registry_generation = 0;
      U64 keymap_generation = 0;
      std::vector<const Command *> commands;
      std::vector<std::string> text;
    } labels;
  } action_menu;

  // A dialog shown by a plugin command via ui::showModal (see
  // Ext/UmkaHostApi.hpp). Deliberately doesn't know about UmkaRunner or
  // any other Ext-layer type — dispatch_result is a fully bound closure
  // (constructed where the modal is opened, in RedactorApp's
  // show_plugin_modal callback) so this file doesn't need those
  // definitions.
  struct PluginModalState {
    bool open = false;
    DeclarativeWidget widget;
    DeclarativeUiState ui_state;
    std::function<void(const std::string &id, const std::string &value)> dispatch_result;
  } plugin_modal;

  struct PluginQuickPickItem {
    std::string id;
    std::string label;
    std::string description;
  };

  struct PluginQuickPickState : PickerState {
    std::string placeholder;
    std::vector<PluginQuickPickItem> items;
    std::function<void(const PluginQuickPickItem *)> on_select;
  } plugin_quick_pick;


  struct FileSwitcherState : PickerState {
    std::vector<std::string> indexed_files;
  } file_switcher;

  // Go to Symbol in Editor (documentSymbol, fetched once and filtered
  // locally) or in Workspace (workspace/symbol, re-queried as the user
  // types). source_path is the file whose language server is asked.
  struct SymbolPickerState : PickerState {
    bool workspace = false;
    std::string source_path;
    bool has_server = false;
    bool loading = false;
    std::vector<LspSymbol> symbols;
    std::string sent_query;         // workspace: query of the last request
    // What the server reports doing ("starting", "indexing 45%"); empty:
    // nothing. Workspace search re-runs when that work ends.
    std::string server_work;
    UZ server_work_ended = 0;       // the server's progress_ended when last checked
    Uint64 query_changed_ticks = 0; // workspace: debounce re-queries
    static constexpr Uint64 QUERY_DEBOUNCE_MS = 150;
    // Chosen while the UI is built; jumped to at the start of the next
    // Frame, like Go to Definition, not halfway through drawing.
    std::optional<LspSymbol> pending_jump;
  } symbol_picker;

  // Outline sidebar view: lists symbols of the active document using
  // textDocument/documentSymbol, updated when file or version changes.
  struct OutlineState {
    std::string source_path;
    UZ requested_version = 0;
    UZ last_version_seen = 0;
    Uint64 last_change_ticks = 0;
    bool has_server = false;
    bool loading = false;
    std::vector<LspSymbol> symbols;
    std::optional<LspSymbol> pending_jump;
    TextInput filter;
    std::unordered_set<std::string> collapsed;
  } outline;

  // Results of Find All References (textDocument/references), shown in the
  // References sidebar panel. Kept separate from the text-search view so a
  // reference search never clobbers the user's search results.
  struct ReferenceHit {
    std::string path;   // file path (normalized)
    int line = 0;       // 1-based
    int column = 0;     // 0-based
    int length = 0;     // length to highlight in the snippet (0 = none)
    std::string text;   // the matched line's text
  };
  struct ReferencesView {
    std::string symbol;                  // the symbol searched, for the header
    std::vector<ReferenceHit> hits;      // sorted by path, then line, then column
    int selected = -1;                   // index into hits
    bool focused = false;                // the panel has keyboard focus (Up/Down/Enter)
    std::set<std::string> collapsed;     // file paths whose group is collapsed
    std::optional<ReferenceHit> pending_jump;  // applied at a safe point, not mid-draw
  } references_view;
  // Populate and open the References panel (sorts hits, shows the sidebar).
  void ShowReferences(const std::string &symbol, std::vector<ReferenceHit> hits);
  // Apply a queued references jump (open the file, move the cursor).
  void UpdateReferencesView();

  // Debounce for the quick-fix lightbulb: when the cursor settles on a line that
  // carries a diagnostic, code actions for it are fetched once, and the bulb
  // shows if any come back. `line` is the line being probed (-1 none).
  struct CodeActionBulbState {
    I32 line = -1;
    Uint64 settle_ticks = 0;
    bool requested = false;
  } code_action_bulb;

  // Insert Color: grids of hues and shades to pick from, and the picked
  // color's hex, which can be typed too. Enter or Insert puts it in the
  // editor at the cursor.
  struct ColorPickerState {
    bool open = false;
    bool hovered = false;
    bool execute = false;      // Enter: insert, as the Insert button does
    Rgba color = 0x3B82F6FF;   // what gets inserted
    HsvColor hsv;              // where it sits in the grids
    TextInput hex;
    bool hex_invalid = false;  // the typed text isn't a color; `color` is the last one that was
  } color_picker;

  // What was right-clicked decides the menu; anywhere else (minimap, title
  // bar, status bar, terminal...) gets none.
  enum class ContextZone { NONE, FILE_TREE, TAB, EDITOR, ACTIVITY_BAR };

  // A place that owns a context menu. Registered while the UI is built (and
  // while the editors are laid out); a right-click picks the last one
  // registered whose rect contains the point, from the previous frame's list.
  // Register outer zones before the ones nested in them.
  struct ContextZoneEntry {
    ContextZone zone = ContextZone::NONE;
    U64 hash = 0;                   // the element whose rect it is (looked up at click time, so it follows scrolling) ...
    Rect rect = {};                 // ... or, with hash 0, this rect
    bool exact = false;             // with a hash: only when it is also the smallest interactive element under the click (so what is drawn over it shadows it)
    std::string target_path = "";   // FILE_TREE; ACTIVITY_BAR: the entry's id
    uint64_t leaf_id = 0;           // TAB, EDITOR
    int tab_pos = -1;               // TAB
  };
  std::vector<ContextZoneEntry> context_zones;       // being built this frame
  std::vector<ContextZoneEntry> context_zones_prev;  // last frame's: what a click resolves against
  void RegisterContextZone(ContextZoneEntry entry) { this->context_zones.push_back(std::move(entry)); }
  const ContextZoneEntry *FindContextZone(Vector2f pos);

  struct ContextMenuState {
    bool open = false;
    Vector2f pos = Vector2f{0, 0};
    ContextZone zone = ContextZone::NONE;
    std::string target_path = "";  // FILE_TREE: the row's path; ACTIVITY_BAR: the entry's id
    uint64_t leaf_id = 0;           // TAB, EDITOR: the pane
    int tab_pos = -1;               // TAB: position in the pane's tab bar
    bool closing = false;           // left button released: close after this frame
    U64 hash = 0;                   // the menu element (set by PutContextMenu): a right-click on the menu itself opens no new one
  } context_menu;

  struct FileOpsState {
    std::string clipboard_path;
    bool rename_open = false;
    std::string rename_target;
    TextInput rename_input;
    bool remove_open = false;
    std::string remove_target;
    bool create_open = false;
    bool create_is_folder = false;
    std::string create_target_dir;
    TextInput create_input;
  } file_ops;

  struct LayoutState {
    bool show_sidebar = true;
    bool show_sidebar_panel = false;
    bool show_term = false;
    F32 sidebar_width = 400;
    F32 terminal_height = 300;
    bool dragging_sidebar = false;
    bool dragging_terminal = false;
    bool dragging_dock_divider = false;
    uint64_t dock_drag_node_id = 0;
    F32 sidebar_edge_x = 0;
    SDL_FRect sidebar_panel_rect = {};
    // Agent mode (--agent) with a file or review open: where the agent panel is, beside the editor.
    SDL_FRect agent_only_panel_rect = {};
    F32 terminal_edge_y = 0;
    F32 terminal_bottom_y = 0;
    F32 terminal_left_x = 0;
    F32 terminal_right_x = 0;
    F32 status_bar_top_y = 0;
  } layout;

  struct MinimapState {
    Rect rect = {};
    bool dragging = false;
    bool show = true;
  } minimap;

  struct SearchState {
    bool show = false;
    bool replace_mode = false;
    bool match_case = false;
    bool whole_word = false;
    bool use_regex = false;
    std::string error;          // why the regex doesn't compile; empty if it does
    bool timed_out = false;     // the regex took too long on this text
    TextInput buf;
    TextInput replace_buf;
    std::vector<BufferRange> matches;
    IZ match_index = 0;
    const Buffer *matches_buffer = nullptr;  // which buffer, and which revision of it,
    U64 matches_revision = 0;                // `matches` were found in
  } search;

  // A press on a file tree row, until the mouse button is released. Moving
  // the mouse turns it into a drag (move the item); releasing without moving
  // is a click (open the file or toggle the folder).
  struct FileTreeDragState {
    std::string drag_path;     // the pressed row; empty when no press
    std::string drop_target;   // folder it would move into, recomputed every frame; empty: nowhere valid
    std::string shown_target;  // last frame's drop_target, which rows highlight (the root's is only known after they're built)
    bool is_dragging = false;  // moved past the threshold
    bool over_row = false;     // a row is under the mouse this frame
    F32 start_x = 0, start_y = 0;

    // FileTree::CanMove, asked once per folder: rows ask every frame, and
    // the answer may have to come from a server.
    std::string checked_target = {};
    bool checked_ok = false;
    bool CanDropOn(const std::string &target)
    {
      if (target != checked_target) {
        checked_target = target;
        checked_ok = FileTree::CanMove(drag_path, target);
      }
      return checked_ok;
    }
  } file_tree_drag;

  struct TabDropZone {
    int editor_index;
    F32 center_x;
    U64 hash;
    uint64_t leaf_id; // Which leaf this drop zone belongs to
  };

  struct TabDragState {
    bool pending = false;
    bool dragging = false;
    int editor_index = -1;
    int source_position = -1;
    uint64_t source_leaf_id = 0;
    F32 start_x = 0, start_y = 0;
    std::string title;
    std::vector<TabDropZone> drop_zones;
    
    // Dock splitting state
    uint64_t drop_leaf_id = 0;
    DockSplitDirection drop_split_dir = DockSplitDirection::NONE;
    bool drop_split_first = false;
  } tab_drag;

  // Drag-to-reorder for the terminal panel's tabs (see PutTerminalArea):
  // the tab held under the mouse button, -1 when none.
  int term_tab_drag = -1;

  // OS file drag and drop state
  bool file_drop_in_progress = false;
  F32 file_drop_x = 0;
  F32 file_drop_y = 0;

  struct GitState {
    GitRepoInfo info;
    Uint64 last_refresh_time = 0;
    Uint64 last_poll_time = 0; // PollGitInfo: one read every 2 seconds
    // The periodic read in flight: a worker fills it, the UI thread applies it (PollGitInfo).
    struct PollJob {
      std::optional<std::string> repo_root;
      GitRepoInfo info;
      bool done = false;
    };
    RefCnt<PollJob> poll_job;
    std::string last_repo_root;
    // Current-line blame cache, same idea: recomputed only when the active
    // file changes or is saved, not on every cursor move.
    std::vector<GitBlameLine> blame;
    std::string blame_path;
    bool blame_was_dirty = false;
  } git;

  struct UnsavedState {
    IZ file_index = 0;
    bool changes = false;
    bool closing_window = false;  // iterating dirty tabs during window close
    // Which single tab instance to actually remove once the user confirms
    // discarding changes — set by CloseTab(window, leaf_id, tab_position)
    // when it defers to this dialog. Unused (left at 0) during
    // closing_window, which discards the editor from every leaf in this
    // window rather than one specific tab.
    uint64_t pending_leaf_id = 0;
    size_t pending_tab_position = 0;
  } unsaved;

  // A save that would overwrite a version someone else wrote: asks first
  // (Overwrite / Reload / Cancel). Checked against the open editors before
  // use: the tab may have closed meanwhile.
  Editor *save_conflict = nullptr;

  // Keyboard navigation for the Popup dialogs drawn by PutPopups (unsaved
  // changes, errors, delete confirmation). Only one such modal is ever open
  // at a time, so a single shared selection index is enough.
  struct PopupNavState {
    IZ selected = 0;
    bool confirm_pressed = false;
    bool cancel_pressed = false;
  } popup_nav;

  // Messages over the window's corner for a few seconds (see Toasts.hpp).
  ToastQueue toasts;
  // Where the toasts were drawn last frame (UI hashes of the card and its x).
  // Clicks on them are taken in Event, before the elements beneath see them:
  // the UI hovers the smallest element under the mouse, whatever is on top.
  struct ToastHit { U64 id, card_hash, x_hash; };
  std::vector<ToastHit> toast_hits;
  U64 toast_hovered_id = 0; // the one the mouse was over last frame; it doesn't expire
  bool HandleToastClick(F32 x, F32 y);
  void ShowToast(std::string text, Toast::Level level = Toast::Level::INFO, std::function<void()> on_click = {});

  // Render-on-demand: true while this window has something that must keep
  // animating frame to frame — a smooth scroll still easing, or a visible toast
  // that has to expire on its own. Drives RedactorApp::WantsFrameNow.
  bool WantsContinuousFrame();

  struct TooltipState {
    U64 hover_hash = 0;
    Uint64 hover_start_ticks = 0;
    static constexpr Uint64 DELAY_MS = 500;
  } tooltip;

  bool pending_close = false;
  std::vector<uint64_t> pending_close_leaves;

  // Cursors
  Owned<SDL_Cursor *, SDL_DestroyCursor> cursor_default;
  Owned<SDL_Cursor *, SDL_DestroyCursor> cursor_ew_resize;
  Owned<SDL_Cursor *, SDL_DestroyCursor> cursor_ns_resize;
  Owned<SDL_Cursor *, SDL_DestroyCursor> cursor_text;
  Owned<SDL_Cursor *, SDL_DestroyCursor> cursor_pointer;

  CmdBuf cmd_buf;
  GfxBuffer gfx_buffer = {};

  bool pending_focus_editor = false;
  std::string screenshot_and_exit_path;
  FilePickerMode pending_dialog_mode = FilePickerMode::OPEN_FILE;

  FilePickerState file_picker;

  // Navigation
  struct NavLocation {
    std::string path;
    BufferCurs cursor;
  };
  std::vector<NavLocation> nav_back_stack;
  std::vector<NavLocation> nav_forward_stack;

  // LSP UI state
  struct LspSymbolRenameState {
    bool open = false;
    TextInput new_name_input;
  } lsp_rename;

  struct LspCodeActionMenuState {
    bool open = false;
    int selected = 0;
    std::vector<LspCodeAction> actions;
  } lsp_code_actions;

  // Mobile / Virtual Accessory Bar
  bool show_accessory_bar = false;
  struct TouchFinger { SDL_FingerID id; F32 x; F32 y; };
  std::vector<TouchFinger> touch_fingers;  // fingers down, in window pixels
  bool accessory_ctrl_latched = false;
  bool accessory_alt_latched = false;
  // Sticky (not latched): keeps Shift on for every accessory key until toggled
  // off, so a no-keyboard device can extend a selection with the arrows.
  bool accessory_shift_sticky = false;
  void ToggleAccessoryBar();
  void PutAccessoryBar(UiBuilder &ui);
  void HandleAccessoryKey(SDL_Keycode key, const char *text = nullptr);

  // Constructor
  RedactorWindow(RedactorApp *app, const char *title, int w, int h);
  // Opens the fonts the config names now, in place of the ones open.
  void ApplyFonts();
  ~RedactorWindow();

  // Main loop
  auto Frame() -> SDL_AppResult;
  auto Event(SDL_Event &event) -> SDL_AppResult;

  // Get the currently active editor in this window
  auto GetEditor() -> Editor*;

  // Carries out a window-level request of the active editor (close, split, open).
  void HandleEditorEvent(const EditorEvent &event);

  // Helpers
  OutputSize GetOutputSize() const;
  // Whether a scrollbar (the UI's, an editor's, a table's or the terminal's)
  // is at (x, y), in pixels.
  bool ScrollbarAt(F32 x, F32 y);
  // Whether a point (x, y) is over the visible Agent Panel
  bool IsOverAgentPanel(F32 x, F32 y) const;
  void RefreshGitInfo(const std::string &repo_root, bool force = false, bool refresh_baselines = false);
  // Sets the window's git state to `fresh` (a read of repo_root), notifying plugins if it changed.
  void ApplyGitInfo(const std::string &repo_root, GitRepoInfo fresh);
  // Re-reads the repository every 2 seconds, on a worker, for a window with a project folder.
  void PollGitInfo();

  // Terminal management
  TerminalUI* GetActiveTerminal();
  TerminalUI* GetLeftTerminal();
  TerminalUI* GetRightTerminal();
  // A new terminal tab, in `cwd` (empty: the project folder).
  TerminalUI* CreateTerminal(const std::string &cwd = "");
  // The same terminal, not in the panel: for a tab of the editor area.
  Box<TerminalUI> MakeTerminal(const std::string &cwd = "");
  // Every terminal of the window: the panel's, then those in editor tabs.
  std::vector<Box<TerminalUI> *> AllTerminals();
  // The terminal in the active pane's tab, or null if it shows something else.
  TerminalUI* PaneTerminal();
  // Whether the keyboard is the panel's terminal's, or the active pane's.
  bool PanelTerminalHasKeys() const;
  bool PaneTerminalHasKeys();
  // The terminal with the keyboard, else the panel's current one (or null).
  TerminalUI* FocusedTerminal();
  // Tells the terminals in panes which of them, if any, has the keyboard.
  void SyncPaneTerminals();
  // Gives the keyboard to the active pane: the terminal panel and every text
  // field let go.
  void FocusPane();
  void BlurTextFields();
  void PumpTerminals();
  static std::string TerminalCwd(const TerminalUI &term);
  void OpenTerminalsInFolder(const std::string &dir);
  // Called when the connection to a server comes up. The terminals made
  // before it are local ones (in the browser, ones that can't run at all):
  // those the user hasn't typed into become shells on the server.
  void MoveIdleTerminalsToRemote();
  // Shows the terminal panel and gives `term` the keyboard: the editor and
  // every text field let go, as on a click in the terminal.
  void FocusTerminal(TerminalUI *term);
  void FocusTerminalIndex(size_t index);
  void CloseTerminal(size_t index);
  void MoveTerminal(size_t from, size_t to);
  void ToggleSplitTerminal();

  // File picker
  void OpenFilePicker(FilePickerMode mode, std::string initial_dir = "");
  void DisplayFilePicker(UiBuilder &ui);
  void OpenFileDialog();

  // Search
  void SelectMatch(IZ index, bool center_scroll = true);
  void UpdateSearchMatches(bool select_first = true);
  bool RefreshSearchMatches();  // when the text changed since they were found; true if it did
  void SearchNextMatch();
  void SearchPrevMatch();
  void ReplaceCurrentMatch();
  void ReplaceAllMatches();

  // Navigation
  void PushNavLocation();
  void NavigateBack();
  void NavigateForward();

  // LSP
  void ApplyWorkspaceEdit(const LspWorkspaceEdit &ws_edit);
  void ApplyCodeAction(const LspCodeAction &action);
  void OpenSymbolPicker(bool workspace);
  // Quick-pick listing every diagnostic across open files (errors first),
  // filterable, that jumps to the chosen one. Reuses the generic quick-pick.
  void OpenDiagnosticsPicker();
  void OpenColorPicker();
  void UpdateSymbolPicker();
  void UpdateOutline();
  void UpdateCodeActionLightbulb();
  void RefreshOutline();
  void GoToSymbol(const LspSymbol &symbol);

  // Keyboard shortcuts
  // The effective bindings, rebuilt when the commands or redactor.toml's
  // [keybindings] changed since.
  auto Keys() -> Keymap &;
  // Runs the command a key press is the shortcut for, if one will. True:
  // the key was used (also for the start of a sequence like Ctrl+K Ctrl+W).
  bool DispatchKey(const SDL_KeyboardEvent &key);
  bool TerminalHasKeys();
  // A text field (a search box, the agent prompt, a popup's input...) has the keyboard.
  bool TextFieldHasKeys();
  bool KeybindingsFilterHasKeys();
  // Whether a text field of Settings (shown) has the keyboard.
  bool SettingsInputHasKeys();
  // A --terminal window showing its Settings instead of its terminals
  // (Ctrl+, or Cmd+,, its gear button; Escape goes back).
  bool terminal_settings_open = false;
  // The active editor has the keyboard: not the terminal or a text field.
  bool EditorHasKeys();
  // Find (or find and replace) in the active editor, from the selection.
  void ShowFind(bool replace);

  // Event handlers
  bool HandleMenuBarEvent(SDL_Event &event);
  bool HandleActionMenuEvent(SDL_Event &event);
  // Touch: two fingers on the text scroll it; one keeps selecting.
  void HandleTouchFinger(SDL_Event &event);
  bool HandleFileSwitcherEvent(SDL_Event &event);
  bool HandleSymbolPickerEvent(SDL_Event &event);
  bool HandlePluginQuickPickEvent(SDL_Event &event);
  bool HandleColorPickerEvent(SDL_Event &event);
  bool HandleFilePickerEvent(SDL_Event &event);
  bool HandlePopupEvent(SDL_Event &event);
  bool IsPopupOpen() const;
  bool HandleSearchEvent(SDL_Event &event);
  bool HandleFileRenameEvent(SDL_Event &event);
  bool HandleFileCreateEvent(SDL_Event &event);
  bool HandleLspRenameEvent(SDL_Event &event);
  bool HandleLspCodeActionsEvent(SDL_Event &event);
  bool HandleAiEditModalEvent(SDL_Event &event);
  bool HandleAiEditPromptEvent(SDL_Event &event);
  bool HandleShortcutEvent(SDL_Event &event);
  bool HandleDapReplEvent(SDL_Event &event);
  bool HandleDapTargetEvent(SDL_Event &event);
  bool HandleSettingsFieldEvent(SDL_Event &event);
  bool HandleKeybindingsFilterEvent(SDL_Event &event);
  bool HandleOutlineFilterEvent(SDL_Event &event);
  bool HandleReferencesPanelEvent(SDL_Event &event);
  bool HandleSearchQueryEvent(SDL_Event &event);
  bool HandleSearchPathEvent(SDL_Event &event);
  bool HandleSearchReplaceEvent(SDL_Event &event);
  bool HandlePluginModalEvent(SDL_Event &event);
  bool HandlePluginPanelEvent(SDL_Event &event);
  bool HandleRoadmapInputEvent(SDL_Event &event);
  // A key or text a focused field didn't use: taken, so the editor behind doesn't get it.
  bool HandleFieldLeftoverKeys(SDL_Event &event);

  // The ordered table behind Event()'s keyboard and click path: popups and
  // modal inputs, the shortcuts, the text fields, the leftover keys. The first
  // layer to take an event ends it.
  struct InputLayer
  {
    const char *name;
    bool (*handle)(RedactorWindow &, SDL_Event &);
  };
  static std::span<const InputLayer> InputLayers();
  bool HandleInputLayers(SDL_Event &event);

  // AI index (delegate to app)
  void IndexWorkspaceForAi(const std::string &root_path);
};

// Helper for Claude integration
ClaudeSelectionInfo GetClaudeSelectionInfo(RedactorWindow &window);
void TryOpenFile(RedactorWindow &window, std::string_view fname);
// Takes ownership of a new editor and shows it in the window's active tab group.
void OpenEditorTab(RedactorWindow &window, Box<Editor> editor);
// Closes `editor` in every window, without the unsaved-changes prompt.
void CloseEditorEverywhere(RedactorApp &app, Editor *editor);
// Closes review tabs whose review was saved or rejected (once per frame).
void CloseFinishedReviews(RedactorApp &app);
void TryOpenNewBuffer(RedactorWindow &window, std::string_view initial_content);
Sessions::SessionData CaptureSession(RedactorWindow &window, const std::string &name = "");
bool RestoreSession(RedactorWindow &window, const Sessions::SessionData &session);

// Tab and dock operations (implemented in RedactorWindow_Tabs.cpp)
void EnsureEditorInTabs(RedactorWindow &window, int editor_index);
void ReorderTab(RedactorWindow &window, uint64_t from_leaf_id, int from_pos, uint64_t to_leaf_id, int to_pos);

// Moving a tab between windows: the Move Tab to New/Next Window commands and
// dragging a tab out of its window. The tab is the one at `position` in leaf
// `leaf_id` of `from`; a split pane it leaves empty closes. MoveTabToWindow
// closes `from` too when that was its last tab and no terminal in it has
// been typed into; MoveTabToNewWindow leaves it open and empty.
bool MoveTabToWindow(RedactorWindow &from, uint64_t leaf_id, size_t position, RedactorWindow &to);
// The new window is `from`'s size, its top-left at (x, y) in screen coordinates.
RedactorWindow *MoveTabToNewWindow(RedactorWindow &from, uint64_t leaf_id, size_t position, int x, int y);

// Where a tab dragged out of `source` lands when let go at (global_x,
// global_y), in screen coordinates (SDL_GetGlobalMouseState's).
struct TabDropOutside {
  enum class Kind { CANCEL, OTHER_WINDOW, NEW_WINDOW } kind = Kind::CANCEL;
  RedactorWindow *window = nullptr;  // OTHER_WINDOW: the window under the point
};
// CANCEL when the point is over `source` itself (its frame included) or the
// tab is `source`'s only one and would just move to a window of its own.
TabDropOutside ResolveTabDropOutside(RedactorWindow &source, uint64_t leaf_id, size_t position,
                                     float global_x, float global_y);
// Resolves and carries out the drop; false when it was a cancel.
bool DropTabOutsideWindow(RedactorWindow &source, uint64_t leaf_id, size_t position,
                          float global_x, float global_y);
// Whether this video driver gives desktop-wide mouse coordinates that match
// window positions (not on Wayland, where windows don't know where they are).
bool GlobalMouseIsReliable();
std::string GetProjectRoot(RedactorWindow &window);
void OpenFile(RedactorWindow &window, std::string_view file);
void OpenFileCallback(void *userdata, const char *const *filelist, int filter);
void ForceCloseTab(RedactorWindow &window, IZ i);
void ForceCloseTabInstance(RedactorWindow &window, uint64_t leaf_id, size_t tab_position);
void CloseTab(RedactorWindow &window, uint64_t leaf_id, size_t tab_position);
int FindFirstDirtyTab(RedactorWindow &window);
void RequestCloseWindow(RedactorWindow &window);
void OpenEmptyFile(RedactorWindow &window);
// The user's save of the current tab: asks first (AskSaveOverwrite) if it
// would overwrite a version someone else wrote.
void SaveFile(RedactorWindow &window);
// Saves the current tab without that check (Save As if it can't be written).
void SaveEditorNow(RedactorWindow &window);
// Save As: asks for a path, then saves the current tab there.
void SaveFileDialog(RedactorWindow &window);
void AskSaveOverwrite(RedactorWindow &window, Editor &editor);
// The file on disk against the tab's text, in the diff viewer.
void OpenDiskDiff(RedactorWindow &window, Editor &editor);
void OpenDiffEditor(RedactorWindow &window, Buffer buf,
                    std::vector<TextLine> segments,
                    const std::string &filename,
                    bool is_file = true);
// A unified diff as text, in the diff viewer (raw lines if it doesn't parse), in a tab named `name`.
void OpenDiffFromText(RedactorWindow &window, const std::string &diff, const std::string &name);
void WatchFileTree(RedactorWindow &window);
void FlushOpenFileQueue(RedactorWindow &window);
void RetargetEditors(RedactorApp &app, const std::string &from, const std::string &to);
void MoveFileTreeItem(RedactorWindow &window, const std::string &src, const std::string &dst_dir);
void TargetEditorAt(RedactorWindow &window, uint64_t leaf_id, F32 x, F32 y);

// Dialog and UI helpers
void OpenFolderDialog(RedactorWindow &window);
bool PutIconButton(UiBuilder &ui, ConstCStr res_id, F32 size, ConstCStr id,
                   bool selected = false, ConstCStr tooltip = nullptr, bool compact = false);
// Shows `text` while the element being built (ui.current) is hovered.
void PutTooltip(UiBuilder &ui, ConstCStr text);
void MaximizeOrRestore(SDL_Window *window);

