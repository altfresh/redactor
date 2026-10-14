#pragma once
#include "RedactorWindow.hpp"
#include "UI/Builder.hpp"
#include "FileTree.hpp"

// RedactorWindow view functions
void PutFileTree(RedactorWindow &window, UiBuilder &ui, FileTree &tree, FileTree::Node &node);
void PutFileTree(RedactorWindow &window, UiBuilder &ui, FileTree &tree, FileTree::ID node_id);
void PutTitleBar(RedactorWindow &window, UiBuilder &ui);
void PutEditorArea(RedactorWindow &window, UiBuilder &ui);
struct DockNode;
void PutDockNode(RedactorWindow &window, UiBuilder &ui, DockNode *node);
void PutTerminalArea(RedactorWindow &window, UiBuilder &ui);
void PutAccessoryBar(RedactorWindow &window, UiBuilder &ui);
void PutStatusBar(RedactorWindow &window, UiBuilder &ui);
void PutCompletions(RedactorWindow &window, UiBuilder &ui);
void PutContextMenu(RedactorWindow &window, UiBuilder &ui);
void PutPopups(RedactorWindow &window, UiBuilder &ui);
void PutActionMenu(RedactorWindow &window, UiBuilder &ui);
void PutFileSwitcher(RedactorWindow &window, UiBuilder &ui);
void PutSymbolPicker(RedactorWindow &window, UiBuilder &ui);
void PutColorPicker(RedactorWindow &window, UiBuilder &ui);
void PutLspModals(RedactorWindow &window, UiBuilder &ui);
void PutAiEditModal(RedactorWindow &window, UiBuilder &ui);
void PutPluginModal(RedactorWindow &window, UiBuilder &ui);
void PutTabDragOverlay(RedactorWindow &window, UiBuilder &ui);
void PutSidebarView(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view);
void PutSidebar(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view);
void PutOutlineView(RedactorWindow &window, UiBuilder &ui);
void ClickFileTreeItem(RedactorWindow &window, const std::string &path);
