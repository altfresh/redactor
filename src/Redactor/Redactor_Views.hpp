#pragma once
#include "Redactor.hpp"
#include "UI/Builder.hpp"
#include "FileTree.hpp"

struct RedactorWindow;

void PutFileTree(Redactor &redactor, UiBuilder &ui, FileTree &tree, FileTree::Node &node);
void PutTitleBar(Redactor &redactor, UiBuilder &ui);
void PutEditorArea(Redactor &redactor, UiBuilder &ui);
struct DockNode;
void PutDockNode(Redactor &redactor, UiBuilder &ui, DockNode *node);
void PutTerminalArea(Redactor &redactor, UiBuilder &ui);
void PutStatusBar(Redactor &redactor, UiBuilder &ui);
void PutCompletions(Redactor &redactor, UiBuilder &ui);
void PutContextMenu(Redactor &redactor, UiBuilder &ui);
void PutPopups(Redactor &redactor, UiBuilder &ui);
void PutActionMenu(Redactor &redactor, UiBuilder &ui);
void PutFileSwitcher(Redactor &redactor, UiBuilder &ui);
void PutLspModals(Redactor &redactor, UiBuilder &ui);
void PutAiEditModal(Redactor &redactor, UiBuilder &ui);
void PutDebugToolbar(Redactor &redactor, UiBuilder &ui);
void PutSidebarView(Redactor &redactor, UiBuilder &ui, SidebarViewKind view);
void PutSidebar(Redactor &redactor, UiBuilder &ui, SidebarViewKind view);

// RedactorWindow overloads
void PutFileTree(RedactorWindow &window, UiBuilder &ui, FileTree &tree, FileTree::Node &node);
void PutTitleBar(RedactorWindow &window, UiBuilder &ui);
void PutEditorArea(RedactorWindow &window, UiBuilder &ui);
void PutDockNode(RedactorWindow &window, UiBuilder &ui, DockNode *node);
void PutTerminalArea(RedactorWindow &window, UiBuilder &ui);
void PutStatusBar(RedactorWindow &window, UiBuilder &ui);
void PutCompletions(RedactorWindow &window, UiBuilder &ui);
void PutContextMenu(RedactorWindow &window, UiBuilder &ui);
void PutPopups(RedactorWindow &window, UiBuilder &ui);
void PutActionMenu(RedactorWindow &window, UiBuilder &ui);
void PutFileSwitcher(RedactorWindow &window, UiBuilder &ui);
void PutLspModals(RedactorWindow &window, UiBuilder &ui);
void PutAiEditModal(RedactorWindow &window, UiBuilder &ui);
void PutDebugToolbar(RedactorWindow &window, UiBuilder &ui);
void PutSidebarView(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view);
void PutSidebar(RedactorWindow &window, UiBuilder &ui, SidebarViewKind view);

