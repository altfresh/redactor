#pragma once
#include "Redactor.hpp"
#include "UI/Builder.hpp"
#include "FileTree.hpp"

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

