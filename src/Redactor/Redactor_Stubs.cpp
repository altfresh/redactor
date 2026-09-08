// Temporary stub implementations for Redactor methods
// These are needed because Redactor.cpp is disabled during the transition to RedactorWindow
// TODO: Remove this file once all code is migrated to RedactorWindow

#include "Redactor.hpp"
#include "TextEngine/Editor.hpp"

// Stub implementations - these should not be called in the new RedactorWindow code
Editor* Redactor::GetEditor() {
  // Stub: Return nullptr during transition
  return nullptr;
}

void Redactor::OpenFileDialog() {
  // Stub: No-op during transition
}

void Redactor::UpdateSearchMatches() {
  // Stub: No-op during transition
}

void Redactor::SearchNextMatch() {
  // Stub: No-op during transition
}

void Redactor::SearchPrevMatch() {
  // Stub: No-op during transition
}

void Redactor::ReplaceCurrentMatch() {
  // Stub: No-op during transition
}

void Redactor::ReplaceAllMatches() {
  // Stub: No-op during transition
}

void Redactor::ApplyWorkspaceEdit(const LspWorkspaceEdit &edit) {
  // Stub: No-op during transition
}

TerminalUI* Redactor::CreateTerminal() {
  // Stub: Return nullptr during transition
  return nullptr;
}

void Redactor::CloseTerminal(size_t index) {
  // Stub: No-op during transition
}

void Redactor::DisplayFilePicker(UiBuilder &ui) {
  // Stub: No-op during transition
}

// Stub implementations for static functions that were in Redactor.cpp
static void CloseTab(Redactor &redactor, IZ i) {
  // Stub: No-op during transition
}

static void OpenFolderDialog(Redactor &redactor) {
  // Stub: No-op during transition
}

static void OpenEmptyFile(Redactor &redactor) {
  // Stub: No-op during transition
}

static void SaveFileDialog(Redactor &redactor) {
  // Stub: No-op during transition
}
