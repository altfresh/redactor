#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Redactor/ColorPicker.hpp"
#include "Services/LspService.hpp"
#include "LSP/LspClient.hpp"
#include "SDL3/SDL_timer.h"
#include <utility>
#include <algorithm>

void RedactorWindow::ApplyWorkspaceEdit(const LspWorkspaceEdit &ws_edit)
{
  this->app->editor_controller.ApplyWorkspaceEdit(ws_edit);
  this->app->FilesChanged();
}

void RedactorWindow::ApplyCodeAction(const LspCodeAction &action)
{
  // Its edit first, then its command (whose edits come back as
  // workspace/applyEdit), as the protocol orders them.
  if (action.edit) {
    this->ApplyWorkspaceEdit(*action.edit);
  }
  if (action.command && this->app->commands.Get(action.command->command)) {
    // One of the app's own (spellcheck's "Add to dictionary"): run here.
    CommandContext ctx(*this);
    this->app->commands.Execute(action.command->command, ctx);
  } else if (action.command) {
    if (Editor *ed = this->GetEditor()) {
      if (LspClient *client = ed->GetLSP()) {
        client->SendReqExecuteCommand(*action.command);
      }
    }
  }
}

void RedactorWindow::OpenColorPicker()
{
  auto &picker = this->color_picker;
  this->action_menu.open = false;
  this->file_switcher.open = false;
  this->symbol_picker.open = false;

  picker.open = true;
  picker.execute = false;
  picker.hex_invalid = false;
  picker.hsv = RgbaToHsv(picker.color);
  picker.hex.buf = RgbaToHex(picker.color);
  picker.hex.cursor = picker.hex.buf.size();
  picker.hex.sel_start = (size_t)-1;
  picker.hex.focused = true;
}

// The language server the symbol picker asks: the one for the file it was
// opened on. Workspace search without such a file falls back to any server
// already running, since workspace/symbol isn't about one file.
static LspClient *SymbolPickerClient(RedactorWindow &window)
{
  auto &picker = window.symbol_picker;
  if (!picker.source_path.empty()) {
    if (LspClient *lsp = window.app->lsp_service->GetClient(picker.source_path)) return lsp;
  }
  if (picker.workspace && !window.app->lsp_service->_clients.empty()) {
    return window.app->lsp_service->_clients.begin()->second.get();
  }
  return nullptr;
}

// Where the picker's symbols land; requests for &picker are its own.
static LspOnResult<std::vector<LspSymbol>> SymbolPickerOnResult(RedactorWindow &window)
{
  auto &picker = window.symbol_picker;
  return [&picker](std::vector<LspSymbol> symbols) {
    picker.symbols = std::move(symbols);
    picker.loading = false;
  };
}

void RedactorWindow::OpenSymbolPicker(bool workspace)
{
  auto &picker = this->symbol_picker;
  // An answer to an earlier opening (maybe the other kind) isn't this one's.
  this->app->lsp_service->CancelRequests(&picker);
  this->action_menu.open = false;
  this->file_switcher.open = false;

  picker.open = true;
  picker.workspace = workspace;
  picker.selected = 0;
  picker.execute = false;
  picker.search.buf.clear();
  picker.search.cursor = 0;
  picker.search.focused = true;
  picker.symbols.clear();
  picker.sent_query.clear();
  picker.loading = false;
  picker.server_work.clear();

  auto *ed = this->GetEditor();
  picker.source_path = (ed && ed->file_target.is_file) ? ed->file_target.filename : "";

  LspClient *lsp = SymbolPickerClient(*this);
  picker.has_server = lsp != nullptr;
  if (!lsp) return;
  picker.server_work_ended = lsp->progress_ended;

  if (workspace) {
    lsp->SendReqWorkspaceSymbol({.query = ""}, &picker, SymbolPickerOnResult(*this));
  } else {
    lsp->SendReqDocumentSymbol({.text_document_uri = picker.source_path}, &picker, SymbolPickerOnResult(*this));
  }
  picker.loading = true;
}

// Called each frame after the LSP service has pumped its messages: for
// workspace search, re-queries once the user has stopped typing for
// QUERY_DEBOUNCE_MS (the answers land through SymbolPickerOnResult).
void RedactorWindow::UpdateSymbolPicker()
{
  auto &picker = this->symbol_picker;
  if (picker.pending_jump) {
    LspSymbol symbol = std::move(*picker.pending_jump);
    picker.pending_jump.reset();
    this->GoToSymbol(symbol);
  }
  if (!picker.open || !picker.has_server) return;
  LspClient *lsp = SymbolPickerClient(*this);
  if (!lsp) return;

  picker.server_work = lsp->state != LspState::INIT_DONE ? "starting"
                       : !lsp->progress.empty() ? LspProgressText(lsp->progress.front())
                       : "";

  if (picker.workspace && picker.search.buf != picker.sent_query &&
      SDL_GetTicks() - picker.query_changed_ticks >= SymbolPickerState::QUERY_DEBOUNCE_MS) {
    picker.sent_query = picker.search.buf;
    lsp->SendReqWorkspaceSymbol({.query = picker.sent_query}, &picker, SymbolPickerOnResult(*this));
    picker.loading = true;
  } else if (picker.workspace && lsp->progress.empty() && lsp->progress_ended != picker.server_work_ended) {
    // Indexing has finished since the last query: what it found may
    // include what that query matched, so ask again.
    lsp->SendReqWorkspaceSymbol({.query = picker.sent_query}, &picker, SymbolPickerOnResult(*this));
    picker.loading = true;
  }
  if (lsp->progress.empty()) {
    picker.server_work_ended = lsp->progress_ended;
  }
}

void RedactorWindow::RefreshOutline()
{
  auto *ed = this->GetEditor();
  std::string cur_path = (ed && ed->file_target.is_file) ? ed->file_target.filename : "";
  if (cur_path.empty()) {
    this->outline.source_path.clear();
    this->outline.symbols.clear();
    this->outline.has_server = false;
    this->outline.loading = false;
    return;
  }

  LspClient *lsp = this->app->lsp_service ? this->app->lsp_service->GetClient(cur_path) : nullptr;
  this->outline.has_server = (lsp != nullptr);
  if (!lsp) {
    this->outline.source_path = cur_path;
    this->outline.symbols.clear();
    this->outline.loading = false;
    return;
  }

  this->outline.source_path = cur_path;
  this->outline.requested_version = lsp->Version(cur_path);
  this->outline.last_version_seen = this->outline.requested_version;
  this->outline.loading = true;

  this->app->lsp_service->CancelRequests(&this->outline);
  lsp->SendReqDocumentSymbol({.text_document_uri = cur_path}, &this->outline, [this, cur_path](std::vector<LspSymbol> symbols) {
    if (this->outline.source_path == cur_path) {
      this->outline.symbols = std::move(symbols);
      this->outline.loading = false;
    }
  });
}

void RedactorWindow::UpdateOutline()
{
  if (this->outline.pending_jump) {
    LspSymbol symbol = std::move(*this->outline.pending_jump);
    this->outline.pending_jump.reset();
    this->GoToSymbol(symbol);
  }

  if (this->sidebar_view != SidebarViewKind::OUTLINE || !this->layout.show_sidebar_panel) {
    return;
  }

  auto *ed = this->GetEditor();
  std::string cur_path = (ed && ed->file_target.is_file) ? ed->file_target.filename : "";
  if (cur_path.empty()) {
    if (!this->outline.source_path.empty()) {
      this->outline.source_path.clear();
      this->outline.symbols.clear();
      this->outline.has_server = false;
      this->outline.loading = false;
    }
    return;
  }

  LspClient *lsp = this->app->lsp_service ? this->app->lsp_service->GetClient(cur_path) : nullptr;
  this->outline.has_server = (lsp != nullptr);
  if (!lsp) {
    if (this->outline.source_path != cur_path || !this->outline.symbols.empty()) {
      this->outline.source_path = cur_path;
      this->outline.symbols.clear();
      this->outline.loading = false;
    }
    return;
  }

  UZ ver = lsp->Version(cur_path);
  Uint64 now = SDL_GetTicks();

  if (cur_path != this->outline.source_path) {
    this->RefreshOutline();
  } else if (ver != this->outline.requested_version) {
    if (ver != this->outline.last_version_seen) {
      this->outline.last_version_seen = ver;
      this->outline.last_change_ticks = now;
    } else if (now - this->outline.last_change_ticks >= 200) {
      this->RefreshOutline();
    }
  } else if (this->outline.symbols.empty() && !this->outline.loading && lsp->state == LspState::INIT_DONE &&
             this->outline.requested_version == 0) {
    this->RefreshOutline();
  }
}

void RedactorWindow::GoToSymbol(const LspSymbol &symbol)
{
  if (symbol.path.empty()) return;
  this->PushNavLocation();
  auto *ed = this->GetEditor();
  if (!ed || !ed->IsFile(symbol.path)) {
    TryOpenFile(*this, symbol.path);
    ed = this->GetEditor();
  }
  if (!ed) return;

  int line = (int)symbol.line;
  int last_line = (int)ed->buffer.lines.size() - 1;
  if (line > last_line) line = last_line;
  if (line < 0) line = 0;
  ed->cursor_a = { line, (int)symbol.column };
  ed->cursor_b = ed->cursor_a;
  ed->CenterScrollToCursor();
}
