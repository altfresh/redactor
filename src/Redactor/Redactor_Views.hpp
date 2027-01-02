#pragma once
#include "RedactorWindow.hpp"
#include "UI/Builder.hpp"
#include "FileTree.hpp"

// Dock and Window Chrome (implemented in Redactor_Views_Dock.cpp)
void PutTitleBar(RedactorWindow &window, UiBuilder &ui);
void PutTabDragOverlay(RedactorWindow &window, UiBuilder &ui);
void PutEditorArea(RedactorWindow &window, UiBuilder &ui);
struct DockNode;
void PutDockNode(RedactorWindow &window, UiBuilder &ui, DockNode *node);
void PutTerminalArea(RedactorWindow &window, UiBuilder &ui);
// Once a frame, before the tab bars: starts a tab drag once the pointer has
// moved far enough, and forgets the last frame's drop zones.
void UpdateTabDrag(RedactorWindow &window);
void PutAccessoryBar(RedactorWindow &window, UiBuilder &ui);
void PutStatusBar(RedactorWindow &window, UiBuilder &ui);

// Sidebar Views (implemented in Redactor_Views_Sidebar.cpp)
void PutSidebar(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view);
void PutSidebarView(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view);
void PutOutlineView(RedactorWindow &window, UiBuilder &ui);
void PutReferencesView(RedactorWindow &window, UiBuilder &ui);
// Shows the Git extension's panel as the sidebar view; false when the extension is missing or disabled.
bool SelectGitPanel(RedactorWindow &window);
// Shows the SQLite extension's panel as the sidebar view; false when the extension is missing or disabled.
bool SelectSqlitePanel(RedactorWindow &window);
// Opens a SQLite database via the extension explorer, falling back to native SqliteView if disabled.
bool OpenSqliteDatabase(RedactorWindow &window, const std::string &path);
// The activity bar's configurable entries in their configured order, hidden ones too.
// The File Tree, Extensions and Settings are always shown and aren't among them.
std::vector<SidebarEntry> SidebarEntries(RedactorWindow &window);
bool SidebarEntryShown(const RedactorApp &app, const std::string &id);
// Shows or hides an entry (the Agent one turns the agent feature on or off) and saves the config.
void SetSidebarEntryShown(RedactorWindow &window, const std::string &id, bool shown);
// Moves an entry delta places along the configured order and saves the config.
void MoveSidebarEntry(RedactorWindow &window, const std::string &id, int delta);

// Popups, Menus, Modals & Pickers (implemented in Redactor_Views_Modals.cpp)
void PutCompletions(RedactorWindow &window, UiBuilder &ui);
void PutMenuBarDropdown(RedactorWindow &window, UiBuilder &ui);
// Rebuilds the title bar's menus: their items' enabled state and shortcuts.
void RefreshMenuBar(RedactorWindow &window);
void PutContextMenu(RedactorWindow &window, UiBuilder &ui);
void PutPopups(RedactorWindow &window, UiBuilder &ui);
void PutActionMenu(RedactorWindow &window, UiBuilder &ui);
void PutFileSwitcher(RedactorWindow &window, UiBuilder &ui);
void PutSymbolPicker(RedactorWindow &window, UiBuilder &ui);
void PutColorPicker(RedactorWindow &window, UiBuilder &ui);
void PutLspModals(RedactorWindow &window, UiBuilder &ui);
void PutAiEditModal(RedactorWindow &window, UiBuilder &ui);
void PutPluginModal(RedactorWindow &window, UiBuilder &ui);
void PutPluginQuickPick(RedactorWindow &window, UiBuilder &ui);

// File Tree Rendering (implemented in Redactor_Views_FileTree.cpp)
// Roadmap (implemented in Redactor_Views_Roadmap.cpp)
void PutRoadmapSidebar(RedactorWindow &window, UiBuilder &ui);
void PutRoadmapTabView(RedactorWindow &window, UiBuilder &ui);
bool LinkActiveEditorCursorToFeature(RedactorWindow &window, std::string_view feature_id);
void ClickFileTreeItem(RedactorWindow &window, const std::string &path);
void PutFileTree(RedactorWindow &window, UiBuilder &ui, FileTree &tree, FileTree::Node &node);
void PutFileTree(RedactorWindow &window, UiBuilder &ui, FileTree &tree, FileTree::ID node_id);
