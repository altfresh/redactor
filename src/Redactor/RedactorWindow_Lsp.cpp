#include "RedactorWindow.hpp"
#include "RedactorApp.hpp"
#include "Redactor/ColorPicker.hpp"
#include "Services/LspService.hpp"
#include "LSP/LspClient.hpp"
#include "SDL3/SDL_timer.h"
#include <utility>
#include <algorithm>
#include <cstdlib>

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

void RedactorWindow::OpenDiagnosticsPicker()
{
  // Gather every diagnostic from every open file; show errors first, then by
  // file and position. The target (path + position) travels in the item id as
  // an index into a vector captured by on_select.
  struct Row { int severity; std::string path; UZ line, col; std::string msg, source, code; };
  std::vector<Row> rows;
  if (this->app) {
    for (auto &ebox : this->app->editor_controller.editors) {
      Editor *ed = ebox.get();
      if (!ed || !ed->file_target.is_file) continue;
      const std::vector<LspDiagnostic> *diags = ed->GetDiagnostics();
      if (!diags) continue;
      for (const LspDiagnostic &d : *diags)
        rows.push_back({d.severity, ed->file_target.filename, d.line_start, d.col_start,
                        d.msg, d.source, d.code});
    }
  }
  std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
    if (a.severity != b.severity) return a.severity < b.severity;  // 1=Error first
    if (a.path != b.path) return a.path < b.path;
    if (a.line != b.line) return a.line < b.line;
    return a.col < b.col;
  });

  auto sev_word = [](int s) -> const char * {
    switch (s) { case 1: return "Error"; case 2: return "Warning"; case 3: return "Info"; default: return "Hint"; }
  };
  auto base_name = [](const std::string &p) -> std::string {
    std::string::size_type pos = p.find_last_of("/\\");
    return pos == std::string::npos ? p : p.substr(pos + 1);
  };

  struct DiagTarget { std::string path; I32 line, col; };
  std::vector<DiagTarget> targets;
  std::vector<RedactorWindow::PluginQuickPickItem> items;
  targets.reserve(rows.size());
  items.reserve(rows.size());
  for (UZ i = 0; i < rows.size(); i++) {
    const Row &r = rows[i];
    std::string msg = r.msg;
    if (std::string::size_type nl = msg.find('\n'); nl != std::string::npos) msg = msg.substr(0, nl);
    std::string label = std::string("[") + sev_word(r.severity)[0] + "] " + msg;
    std::string desc = base_name(r.path) + ":" + std::to_string(r.line + 1) + "  ·  " + sev_word(r.severity);
    if (!r.source.empty()) {
      desc += " (" + r.source;
      if (!r.code.empty()) desc += ":" + r.code;
      desc += ")";
    }
    items.push_back({std::to_string((int)i), std::move(label), std::move(desc)});
    targets.push_back({r.path, (I32)r.line, (I32)r.col});
  }

  auto &picker = this->plugin_quick_pick;
  // Cancel any in-flight quick pick (e.g. a plugin's) before taking it over.
  if (picker.open && picker.on_select) {
    auto cb = std::move(picker.on_select);
    picker.on_select = nullptr;
    cb(nullptr);
  }
  this->action_menu.open = false;
  this->symbol_picker.open = false;
  this->file_switcher.open = false;

  picker.open = true;
  picker.selected = 0;
  picker.execute = false;
  picker.hovered = false;
  picker.search.buf.clear();
  picker.search.cursor = 0;
  picker.search.sel_start = (size_t)-1;
  picker.search.focused = true;
  picker.placeholder = rows.empty() ? "No problems in open files" : "Go to Problem...";
  picker.items = std::move(items);
  picker.item_count = (IZ)picker.items.size();
  picker.on_select = [this, targets = std::move(targets)](const RedactorWindow::PluginQuickPickItem *item) {
    if (!item) return;
    int idx = std::atoi(item->id.c_str());
    if (idx < 0 || idx >= (int)targets.size()) return;
    const DiagTarget &t = targets[idx];
    this->PushNavLocation();
    Editor *ed = this->GetEditor();
    if (!ed || !ed->IsFile(t.path)) {
      TryOpenFile(*this, t.path);
      ed = this->GetEditor();
    }
    if (!ed) return;
    I32 line = t.line;
    I32 last_line = (I32)ed->buffer.lines.size() - 1;
    if (line > last_line) line = last_line;
    if (line < 0) line = 0;
    I32 col = t.col;
    I32 line_len = (I32)ed->buffer.lines[line].data.size();
    if (col > line_len) col = line_len;
    if (col < 0) col = 0;
    ed->cursor_a = ed->cursor_b = {line, col};
    ed->CenterScrollToCursor();
  };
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

void RedactorWindow::ShowReferences(const std::string &symbol, std::vector<RedactorWindow::ReferenceHit> hits)
{
  std::sort(hits.begin(), hits.end(), [](const ReferenceHit &a, const ReferenceHit &b) {
    if (a.path != b.path) return a.path < b.path;
    if (a.line != b.line) return a.line < b.line;
    return a.column < b.column;
  });
  this->references_view.symbol = symbol;
  this->references_view.hits = std::move(hits);
  this->references_view.selected = this->references_view.hits.empty() ? -1 : 0;
  this->references_view.focused = !this->references_view.hits.empty();
  this->references_view.collapsed.clear();
  this->references_view.pending_jump.reset();
  this->sidebar_view = SidebarViewKind::REFERENCES;
  this->layout.show_sidebar = true;
  this->layout.show_sidebar_panel = true;
}

void RedactorWindow::UpdateReferencesView()
{
  if (!this->references_view.pending_jump) return;
  ReferenceHit hit = std::move(*this->references_view.pending_jump);
  this->references_view.pending_jump.reset();
  this->PushNavLocation();
  Editor *ed = this->GetEditor();
  if (!ed || !ed->IsFile(hit.path)) {
    TryOpenFile(*this, hit.path);
    ed = this->GetEditor();
  }
  if (!ed) return;
  int line = hit.line - 1;  // hits are 1-based
  int last_line = (int)ed->buffer.lines.size() - 1;
  if (line > last_line) line = last_line;
  if (line < 0) line = 0;
  int col = hit.column;
  int line_len = (int)ed->buffer.lines[line].data.size();
  if (col > line_len) col = line_len;
  if (col < 0) col = 0;
  ed->cursor_a = {line, col};
  ed->cursor_b = (hit.length > 0) ? BufferCurs{line, std::min(col + hit.length, line_len)} : ed->cursor_a;
  ed->CenterScrollToCursor();
}

void RedactorWindow::UpdateCodeActionLightbulb()
{
  Editor *ed = this->GetEditor();
  auto reset = [&] {
    if (this->code_action_bulb.line != -1) this->code_action_bulb = {};
    if (ed && ed->lsp_code_action_preview) ed->ClearCodeActionPreview();
  };
  if (!ed || !ed->file_target.is_file) { reset(); return; }

  // Only probe a line that carries a diagnostic — that keeps requests rare and
  // targets the common quick-fix case.
  I32 line = ed->cursor_a.line;
  bool on_diag = false;
  if (const std::vector<LspDiagnostic> *diags = ed->GetDiagnostics()) {
    for (const LspDiagnostic &d : *diags) {
      if (line >= (I32)d.line_start && line <= (I32)d.line_end) { on_diag = true; break; }
    }
  }
  LspClient *lsp = this->app->lsp_service ? this->app->lsp_service->GetClient(ed->file_target.filename) : nullptr;
  if (!lsp || !on_diag) { reset(); return; }

  Uint64 now = SDL_GetTicks();
  if (line != this->code_action_bulb.line) {
    this->code_action_bulb.line = line;
    this->code_action_bulb.settle_ticks = now;
    this->code_action_bulb.requested = false;
    ed->ClearCodeActionPreview();
  } else if (!this->code_action_bulb.requested && now - this->code_action_bulb.settle_ticks >= 250) {
    this->code_action_bulb.requested = true;
    ed->RequestCodeActionPreview();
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
