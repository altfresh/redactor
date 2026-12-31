#include "Editor.hpp"
#include "Buffer.hpp"
#include "TextEngine/Tabs.hpp"
#include <algorithm>
#include <cmath>
#include "Ext/HighlightScopes.hpp"

#include "Gfx/ResourcePack.hpp"
#include "UI/Theme.hpp"
#include "LSP/LspClient.hpp"
#include "Basics/FS.hpp"
#include "Basics/Clipboard.hpp"
#include "SDL3/SDL_clipboard.h"
#include "SDL3/SDL_events.h"
#include "SDL3/SDL_mouse.h"
#include "SDL3/SDL_timer.h"
#include "TextEngine/Diff.hpp"
#include "TextEngine/DiffVis.hpp"
#include "TextEngine/DocDetect.hpp"
#include "TextEngine/TableView.hpp"
#include "TextEngine/TextEngine.hpp"
#include "TextEngine/Buffer.hpp"
#include "Doctor/Doctor.hpp"
#include "TextEngine/TxtActionLog.hpp"
#include "TextEngine/FoldDetector.hpp"
#include "TextEngine/MergeView.hpp"
#include "Services/GitService.hpp"
#include <cctype>
#include <chrono>
#include <exception>
#include <stdexcept>

using namespace std::chrono_literals;

static auto _EdFindMatchingBracket(const Buffer &buffer, BufferCurs pos) -> std::pair<std::optional<BufferCurs>, std::optional<BufferCurs>>
{
  if (pos.line < 0 || pos.line >= (int)buffer.lines.size()) return { std::nullopt, std::nullopt };
  const auto &line = buffer.lines[pos.line];
  if (line.data.size() == 0) return { std::nullopt, std::nullopt };

  int check_col = -1;
  char ch = 0;
  if (pos.column < (int)line.data.size()) {
    char c = line.data.c_str()[pos.column];
    if (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}') {
      check_col = pos.column;
      ch = c;
    }
  }
  if (check_col == -1 && pos.column > 0 && pos.column - 1 < (int)line.data.size()) {
    char c = line.data.c_str()[pos.column - 1];
    if (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}') {
      check_col = pos.column - 1;
      ch = c;
    }
  }

  if (check_col == -1) {
    return { std::nullopt, std::nullopt };
  }

  bool forward = (ch == '(' || ch == '[' || ch == '{');
  char open_ch = ch;
  char close_ch = 0;
  if (ch == '(') close_ch = ')';
  else if (ch == ')') { open_ch = ')'; close_ch = '('; }
  else if (ch == '[') close_ch = ']';
  else if (ch == ']') { open_ch = ']'; close_ch = '['; }
  else if (ch == '{') close_ch = '}';
  else if (ch == '}') { open_ch = '}'; close_ch = '{'; }

  int depth = 0;
  if (forward) {
    for (int l = pos.line; l < (int)buffer.lines.size(); l++) {
      const auto &cur_line = buffer.lines[l];
      int start_c = (l == pos.line) ? check_col : 0;
      for (int c = start_c; c < (int)cur_line.data.size(); c++) {
        char cur = cur_line.data[c];
        if (cur == open_ch) {
          depth++;
        } else if (cur == close_ch) {
          depth--;
          if (depth == 0) {
            return { BufferCurs{ pos.line, check_col }, BufferCurs{ l, c } };
          }
        }
      }
    }
  } else {
    for (int l = pos.line; l >= 0; l--) {
      const auto &cur_line = buffer.lines[l];
      int start_c = (l == pos.line) ? check_col : (int)cur_line.data.size() - 1;
      for (int c = start_c; c >= 0; c--) {
        char cur = cur_line.data[c];
        if (cur == open_ch) {
          depth++;
        } else if (cur == close_ch) {
          depth--;
          if (depth == 0) {
            return { BufferCurs{ pos.line, check_col }, BufferCurs{ l, c } };
          }
        }
      }
    }
  }
  return { std::nullopt, std::nullopt };
}

static
auto _EdMakeDocInfo(Editor &editor) -> DocumentInfo
{
  return DocumentInfo{
    .buffer = editor.buffer,
    .cursor = editor.cursor_a,
    .filename = editor.file_target.filename,
    .file_extension = {},
    .hl = editor.hl,
  };
}

auto OverlaySegments(const std::vector<TextSeg> &base, const std::vector<TextSeg> &overlays) -> std::vector<TextSeg>
{
  if (overlays.empty()) return base;
  if (base.empty()) return overlays;

  std::vector<TextSeg> result;
  result.reserve(base.size() + overlays.size());

  size_t b_idx = 0;
  std::optional<TextSeg> cur_base;
  if (b_idx < base.size()) cur_base = base[b_idx++];

  auto emit = [&](TextSeg seg) {
    if (seg.range.from.column >= seg.range.to.column) return;
    if (!result.empty() &&
        result.back().color == seg.color &&
        result.back().style == seg.style &&
        result.back().range.to == seg.range.from) {
      result.back().range.to = seg.range.to;
    } else {
      result.push_back(seg);
    }
  };

  for (const auto &ov : overlays) {
    if (ov.range.from.column >= ov.range.to.column) continue;

    // Consume all base segments that end before or at ov.range.from.column
    while (cur_base && cur_base->range.to.column <= ov.range.from.column) {
      emit(*cur_base);
      if (b_idx < base.size()) cur_base = base[b_idx++];
      else cur_base = std::nullopt;
    }

    // If cur_base partially starts before ov.range.from.column, emit the leading part
    if (cur_base && cur_base->range.from.column < ov.range.from.column) {
      TextSeg lead = *cur_base;
      lead.range.to.column = ov.range.from.column;
      emit(lead);
      cur_base->range.from.column = ov.range.from.column;
    }

    // Emit the overlay segment
    emit(ov);

    // Skip/trim base segments that fall inside or overlap the overlay segment
    while (cur_base && cur_base->range.to.column <= ov.range.to.column) {
      if (b_idx < base.size()) cur_base = base[b_idx++];
      else cur_base = std::nullopt;
    }

    // If cur_base extends past the overlay, trim its start to ov.range.to.column
    if (cur_base && cur_base->range.from.column < ov.range.to.column) {
      cur_base->range.from.column = ov.range.to.column;
    }
  }

  // Emit remaining base segments
  if (cur_base) emit(*cur_base);
  while (b_idx < base.size()) emit(base[b_idx++]);

  return result;
}

static HighlightStyle _EdResolveSemanticColor(const Editor &editor, std::string_view token_type)
{
  std::string scope_name = "editor.scope." + std::string(token_type);
  auto id = editor.hl.Map(scope_name);
  if (id != 0) {
    if (auto style = editor.hl.Get(id)) return *style;
  }

  // Fallback mappings according to standard LSP semantic token types
  const char *fallback_scope = nullptr;
  if (token_type == "class" || token_type == "struct" || token_type == "interface" ||
      token_type == "enum" || token_type == "typeParameter" || token_type == "namespace") {
    fallback_scope = "editor.scope.type";
  } else if (token_type == "method") {
    fallback_scope = "editor.scope.function";
  } else if (token_type == "property" || token_type == "parameter") {
    fallback_scope = "editor.scope.variable";
  } else if (token_type == "enumMember" || token_type == "number") {
    fallback_scope = "editor.scope.constant";
  } else if (token_type == "macro") {
    fallback_scope = "editor.scope.constant";
  } else if (token_type == "modifier") {
    fallback_scope = "editor.scope.keyword";
  } else if (token_type == "regexp") {
    fallback_scope = "editor.scope.string";
  }

  if (fallback_scope) {
    auto fid = editor.hl.Map(fallback_scope);
    if (fid != 0) {
      if (auto style = editor.hl.Get(fid)) return *style;
    }
  }

  return editor.hl.GetOr(editor.hl.Map("ui.text"), {0xCCCCCCFF});
}

void Editor::RebuildSemanticHighlights(const std::vector<TextLine> &base_lines)
{
  this->semantic_highlight_lines = base_lines;
  this->semantic_highlight_revision = this->buffer.revision;
  this->semantic_highlight_valid = true;

  if (this->lsp_semantic_tokens.empty()) return;

  size_t tok_idx = 0;
  size_t num_tokens = this->lsp_semantic_tokens.size();

  for (size_t line_idx = 0; line_idx < this->semantic_highlight_lines.size() && tok_idx < num_tokens; line_idx++) {
    if (this->lsp_semantic_tokens[tok_idx].line < (I64)line_idx) {
      while (tok_idx < num_tokens && this->lsp_semantic_tokens[tok_idx].line < (I64)line_idx) {
        tok_idx++;
      }
      if (tok_idx >= num_tokens) break;
    }
    if (this->lsp_semantic_tokens[tok_idx].line > (I64)line_idx) {
      continue;
    }

    std::vector<TextSeg> line_overlays;
    while (tok_idx < num_tokens && this->lsp_semantic_tokens[tok_idx].line == (I64)line_idx) {
      const auto &tok = this->lsp_semantic_tokens[tok_idx++];
      if (tok.start_col >= tok.end_col) continue;

      HighlightStyle st = _EdResolveSemanticColor(*this, tok.token_type);
      line_overlays.push_back({
        .range = {
          .from = { (int)line_idx, (int)tok.start_col },
          .to   = { (int)line_idx, (int)tok.end_col }
        },
        .color = st.color,
        .style = SegStyleBits(st),
      });
    }

    if (line_overlays.empty()) continue;

    this->semantic_highlight_lines[line_idx].segments =
      OverlaySegments(this->semantic_highlight_lines[line_idx].segments, line_overlays);
  }
}

auto Editor::GetHighlights() -> const std::vector<TextLine> &
{
  const std::vector<TextLine> *base_lines = nullptr;
  if (!this->is_diff && this->extension && this->ext_state) {
    auto doc = _EdMakeDocInfo(*this);
    base_lines = &this->extension->GetHighlights(*this->ext_state, doc);
  } else if (this->is_diff) {
    return this->diff_segments;
  } else {
    // Plain text segments for files without syntax highlighting, built
    // again only when the text or its color changed.
    Rgba text_color = this->hl.GetOr(this->hl.Map("editor.text"), {0xEEEEEEFF}).color;
    if (this->plain_segments_revision != this->buffer.revision || this->plain_segments_color != text_color) {
      this->plain_segments_revision = this->buffer.revision;
      this->plain_segments_color = text_color;
      this->plain_segments.resize(this->buffer.lines.size());
      for (I32 i = 0; i < (I32)this->buffer.lines.size(); i++) {
        auto &tl = this->plain_segments[i];
        tl.style = TextLine::Style::DEFAULT;
        I32 col_end = (I32)this->buffer.lines[i].length;
        if (col_end > 0) {
          tl.segments = {{{{i, 0}, {i, col_end}}, text_color}};
        } else {
          tl.segments.clear();
        }
      }
    }
    base_lines = &this->plain_segments;
  }

  if (!this->lsp_semantic_tokens.empty() && this->lsp_semantic_tokens_revision == this->buffer.revision) {
    if (!this->semantic_highlight_valid || this->semantic_highlight_revision != this->buffer.revision) {
      this->RebuildSemanticHighlights(*base_lines);
    }
    return this->semantic_highlight_lines;
  }
  return *base_lines;
}

static
auto _EdGetViewInfo(Editor &editor) -> TextViewInfo
{
  // Not in a large file: the search can run to its end, every frame.
  auto [mb_a, mb_b] = editor.is_large_file ? std::pair<std::optional<BufferCurs>, std::optional<BufferCurs>>{}
                                           : _EdFindMatchingBracket(editor.buffer, editor.cursor_a);

  TextViewInfo view {
    .font_id = "font.code",
    .scroll = editor.view.scroll,
    .scroll_x = editor.view.scroll_x,
    .view_box = editor.TextRect(), // below the breadcrumb bar
    .buffer = editor.buffer,
    .cursor_a = editor.cursor_a,
    .cursor_b = editor.cursor_b,
    .is_focused = editor.is_focused,
    .word_wrap = editor.word_wrap,
    .is_markdown = editor.is_markdown,
    .hl = editor.hl,
    .lines = editor.GetHighlights(),
    .md_tables = editor.is_markdown ? &editor.md_tables : nullptr,
    .fold_ranges = &editor.fold_ranges,
    .folded_lines = &editor.folded_lines,
    .conflict_blocks = &editor.conflict_blocks,
    .review_hunks = editor.is_diff ? nullptr : (editor.read_only ? &editor.display_hunks : &editor.Hunks()),
    .review_hits = &editor.review_hits,
    .is_review = editor.review.has_value(),
    .show_hunk_controls = !editor.read_only,
    .compact_hunk_controls = (bool)editor.merge_view,
    .ghost_text = editor.ghost.text,
    .ghost_cursor = editor.ghost.cursor,
    .preedit_text = editor.ime_preedit,
    .preedit_cursor = editor.cursor_a,
    .matching_bracket_a = mb_a,
    .matching_bracket_b = mb_b,
    .diagnostics = editor.GetDiagnostics(),
    .symbol_highlights = &editor.lsp_highlights,
    .inlay_hints = &editor.lsp_inlay_hints,
    .decorations = editor.GetPluginDecorations(),
    .spell_marks = &editor.SpellMarks(),
    .extra_cursors = &editor.extra_cursors,
    .gutter_diffs = !editor.is_diff ? &editor.gutter_diffs : nullptr,
    .hover_pos = editor.is_hovered ? editor.hover_pos : Vector2f{-1.0f, -1.0f},
    .code_action_line = editor.HasCodeActionLightbulb() ? editor.cursor_a.line : -1,
    .breakpoints = &editor.breakpoints,
    .bookmarks = &editor.bookmarks,
    .execution_line = editor.execution_line,
    .is_block_cursor = editor.vim_mode && editor.vim_state.mode != VimMode::INSERT,
    .show_whitespace = editor.show_whitespace,
    .show_indent_guides = editor.show_indent_guides,
    // A level is a tab stop in a file indented with tabs, else its indent size.
    .indent_unit = editor.doc_info.indent_style == DocIndentStyle::SPACES && editor.doc_info.indent_size > 0
                     ? (I32)editor.doc_info.indent_size : editor.res->tab_width,
    .large_file = editor.is_large_file,
    .max_line_width_cache = &editor.max_line_width_cache,
    .wrap_rows_cache = &editor.wrap_rows_cache,
    .vscrollbar = editor.show_vscrollbar ? &editor.vscrollbar : nullptr,
    .hscrollbar = editor.show_hscrollbar ? &editor.hscrollbar : nullptr,
  };

  return view;
}

static
auto _EdStage(Editor &editor) -> void
{
  editor.action_log.NewBatch();
}

// Multi-cursor edits run last cursor first, so the cursors after the one just
// edited are already placed: moves cursors[first..] (all at or past `old_to`)
// by the edit that made the text up to `old_to` end at `new_to` instead.
static
auto _EdShiftCursorsPast(std::vector<CursorPair> &cursors, size_t first, BufferCurs old_to, BufferCurs new_to) -> void
{
  auto shift = [&](BufferCurs pos) -> BufferCurs {
    if (pos.line == old_to.line) return {new_to.line, new_to.column + pos.column - old_to.column};
    return {pos.line + new_to.line - old_to.line, pos.column};
  };
  for (size_t j = first; j < cursors.size(); j++) {
    cursors[j].active = shift(cursors[j].active);
    cursors[j].anchor = shift(cursors[j].anchor);
  }
}

static
auto _EdFocusCursor(Editor &editor)
{
  auto text_view = _EdGetViewInfo(editor);
  text_view.KeepCursorInViewport(*editor.res);
  editor.target_scroll = text_view.scroll;
  editor.target_scroll_x = text_view.scroll_x;
}

// Asks for completions at the cursor; the answer replaces the list.
static
auto _EdRequestCompletions(Editor &editor, LspClient &lsp_client) -> void
{
  lsp_client.SendReqComplete({
    .text_document_uri = editor.file_target.filename,
    .cursor_line = editor.cursor_a.line,
    .cursor_column = editor.cursor_a.column
  }, &editor, [&editor](std::vector<LspCompletion> completions) {
    editor.lsp_completions = std::move(completions);
  });
}

// The start of a conflict marker line. Only a trigger for _EdRefreshConflicts:
// a false match costs one scan, a miss leaves hunks stale until the next refresh.
static
auto _EdIsMarkerLine(std::string_view line) -> bool
{
  return line.starts_with("<<<<<<<") || line.starts_with("|||||||") ||
         line.starts_with("=======") || line.starts_with(">>>>>>>");
}

static
auto _EdIsMarkerLine(const Buffer &buf, I32 line) -> bool
{
  return line >= 0 && line < (I32)buf.lines.size() && _EdIsMarkerLine(buf.lines[line].data);
}

static
auto _EdTextHasMarkerLine(std::string_view text) -> bool
{
  for (size_t start = 0; start <= text.size();) {
    size_t end = text.find('\n', start);
    if (end == std::string_view::npos) end = text.size();
    if (_EdIsMarkerLine(text.substr(start, end - start))) return true;
    start = end + 1;
  }
  return false;
}

// A review's buffer is Claude's proposal, not a merge result: markers in it
// are just text.
static
auto _EdRefreshConflicts(Editor &editor) -> void
{
  editor.conflict_blocks = editor.review ? std::vector<ConflictBlock>{} : DetectConflictBlocks(editor.buffer);
  editor.conflict_hunks = HunksFromConflictBlocks(editor.conflict_blocks);
}

static
auto _EdInvalidateSrc(Editor &editor) -> void
{
  if (editor.extension && editor.ext_state) {
    auto doc = _EdMakeDocInfo(editor);
    editor.extension->OnBufferOpen(*editor.ext_state, doc);
  }
  editor.is_dirty = true;
  editor.gutter_diff_dirty = true;
  editor.last_edit_time = SDL_GetTicks();
  editor.completions_debounce = std::chrono::system_clock::now();
  editor.completion_selected = 0;
  editor.lsp_completions.clear();
  if (LspClient *lsp_client = editor.GetLSP(); lsp_client) {
    lsp_client->SendChangeFile({
      .path = editor.file_target.filename,
      .file = editor.buffer.GetRange(editor.buffer.GetWholeRange())
    });
  }
  editor.enable_completions = true;

  // Redetect foldable ranges; prune any folded_lines that no longer exist.
  // A large file has none: that would scan all of it on every edit.
  editor.fold_ranges = editor.is_large_file ? std::vector<FoldRange>{} : DetectFoldRanges(editor.buffer);
  std::set<I32> valid_folded;
  for (I32 sl : editor.folded_lines) {
    for (const auto &fr : editor.fold_ranges) {
      if (fr.start_line == sl) { valid_folded.insert(sl); break; }
    }
  }
  editor.folded_lines = std::move(valid_folded);

  if (editor.on_document_changed && editor.file_target.is_file && !editor.file_target.filename.empty()) {
    editor.on_document_changed(editor.file_target.filename);
  }

  _EdRefreshConflicts(editor);

  if (editor.is_markdown) {
    editor.md_tables = ParseMdTables(editor.buffer);
  }
}

// Moves the bookmarks with their lines' text for an edit about to be made
// (a removal needs the lines as they still are). Lines broken off at a
// line's start push it down; lines removed whole lose theirs; a line whose
// tail joins the one above takes its bookmark there.
static void _EdShiftBookmarks(Editor &editor, const TxtAction &edit)
{
  if (editor.bookmarks.empty()) return;
  std::set<I32> moved;
  if (edit.type == TxtAction::Type::INSERT) {
    BufferCurs at = edit.range.from;
    I32 added = (I32)std::count(edit.txt.begin(), edit.txt.end(), '\n');
    if (added == 0) return;
    for (I32 b : editor.bookmarks) {
      moved.insert(b > at.line || (b == at.line && at.column == 0) ? b + added : b);
    }
  } else {
    BufferCurs from = edit.range.from, to = edit.range.to;
    if (to < from) std::swap(from, to);
    I32 removed = to.line - from.line;
    if (removed == 0) return;
    bool to_left = to.column == 0 || to.column < editor.buffer.LineLength(to.line);
    for (I32 b : editor.bookmarks) {
      if (b < from.line) moved.insert(b);
      else if (b == from.line) { if (from.column > 0) moved.insert(b); }
      else if (b < to.line) continue;
      else if (b == to.line) { if (to_left) moved.insert(from.line); }
      else moved.insert(b - removed);
    }
  }
  editor.bookmarks = std::move(moved);
}

static
auto _EdPerformEdit(Editor &editor, const TxtAction &edit) -> void
{
  if (!editor.IsEditable()) {
    return;
  }

  _EdShiftBookmarks(editor, edit);

  // Conflict hunks are refreshed only when the edit touches a marker line,
  // so typing stays free of a full-buffer scan (#436).
  bool marker_edit = _EdTextHasMarkerLine(edit.txt) || _EdIsMarkerLine(editor.buffer, edit.range.from.line) ||
                     (edit.type == TxtAction::Type::REMOVE && _EdIsMarkerLine(editor.buffer, edit.range.to.line));

  TextEdit ts_edit;
  if (edit.type == TxtAction::Type::INSERT) {
    ts_edit.kind = TextEdit::Kind::INSERT;
    ts_edit.range.from = edit.range.from;
    ts_edit.value = edit.txt;

    editor.cursor_a = editor.buffer.Insert(edit.range.from, edit.txt);
    editor.cursor_b = editor.cursor_a;
    ts_edit.range.to = editor.cursor_a;
  } else if (edit.type == TxtAction::Type::REMOVE) {
    ts_edit.kind = TextEdit::Kind::REMOVE;
    ts_edit.range = edit.range;
    ts_edit.value = edit.txt;

    editor.cursor_a = editor.buffer.Remove(edit.range);
    editor.cursor_b = editor.cursor_a;
  }

  if (editor.review) {
    ShiftReviewHunks(editor.review->hunks, edit);
  }

  if (LspClient *lsp_client = editor.GetLSP(); lsp_client) {
    // An insert at `from` of the text as the buffer took it (tabs become
    // spaces, \r goes), or the removed range replaced by nothing. An undone
    // removal's range is the text it puts back, not one to replace.
    bool insert = edit.type == TxtAction::Type::INSERT;
    BufferCurs to = insert ? edit.range.from : edit.range.to;
    std::string text = insert ? editor.buffer.GetRange({edit.range.from, editor.cursor_a}) : "";
    lsp_client->SendEditFile({
      .path = editor.file_target.filename,
      .edit = text,
      .from_line = edit.range.from.line,
      .from_column = edit.range.from.column,
      .to_line = to.line,
      .to_column = to.column,
    });

    editor.lsp_completions.clear();
    _EdRequestCompletions(editor, *lsp_client);
  }

  if (editor.extension && editor.ext_state) {
    auto doc = _EdMakeDocInfo(editor);
    Doctor::Profile("Extension::OnBufferEdit", [&]{
      editor.extension->OnBufferEdit(*editor.ext_state, doc, ts_edit);
    });
  }
  // The line the edit left the cursor on: typing a marker's last character,
  // or a newline that ends one, makes the line a marker only now.
  // An edit that adds or removes lines moves the conflicts below it.
  bool lines_moved = !editor.conflict_blocks.empty() &&
                     (edit.type == TxtAction::Type::INSERT ? edit.txt.find('\n') != std::string::npos
                                                           : edit.range.from.line != edit.range.to.line);
  if (marker_edit || lines_moved || _EdIsMarkerLine(editor.buffer, edit.range.from.line)) {
    _EdRefreshConflicts(editor);
  }
  // Typing doesn't go through _EdInvalidateSrc: keep the drawn tables in
  // step with the text (edited cells, rows added or removed, lines above
  // moving them).
  if (editor.is_markdown) {
    editor.md_tables = ParseMdTables(editor.buffer);
  }
  editor.is_dirty = true;
  // Every edit is a change for listeners (events.onDidChange, document panels).
  if (editor.on_document_changed && editor.file_target.is_file && !editor.file_target.filename.empty()) {
    editor.on_document_changed(editor.file_target.filename);
  }
  editor.completions_debounce = std::chrono::system_clock::now();
  editor.completion_selected = 0;
  editor.enable_completions = true;
  // The text view is hidden behind a table, and scrolling it to the cursor
  // rebuilds every line's highlights: per edit, a table action on a large
  // file took seconds.
  if (!editor.IsTableShown()) _EdFocusCursor(editor);
}

static
auto _EdDo(Editor &editor, TxtAction action)
{
  editor.action_log.Do([&editor](TxtAction a) { _EdPerformEdit(editor, a); }, action);
}

static
auto _EdUndo(Editor &editor)
{
  editor.action_log.Undo([&editor](TxtAction a) { _EdPerformEdit(editor, a); });
}

static
auto _EdRedo(Editor &editor)
{
  editor.action_log.Redo([&editor](TxtAction a) { _EdPerformEdit(editor, a); });
}

static
auto _EdPaste(Editor &editor) -> void
{
  std::string clip_str = Clipboard::GetText();
  if (clip_str.empty()) return;
  if (!editor.extra_cursors.empty()) {
    // Split clipboard by newline
    std::vector<std::string> lines;
    size_t start = 0;
    for (size_t i = 0; i <= clip_str.size(); i++) {
      if (i == clip_str.size() || clip_str[i] == '\n') {
        lines.push_back(clip_str.substr(start, i - start));
        start = i + 1;
      }
    }
    auto all = editor.GetAllCursors();
    if (lines.size() == all.size()) {
      // Distribute one line per cursor — use the multi-cursor Insert path
      // Process in reverse document order
      _EdStage(editor);
      std::vector<CursorPair> updated(all.size());
      for (int i = (int)all.size() - 1; i >= 0; i--) {
        auto &cp = all[i];
        BufferCurs old_to = std::max(cp.active, cp.anchor);
        if (!editor.buffer.CursorsEqual(cp.active, cp.anchor)) {
          BufferRange sel = {cp.active, cp.anchor};
          if (sel.from > sel.to) std::swap(sel.from, sel.to);
          editor.cursor_a = sel.to; editor.cursor_b = sel.from;
          _EdDo(editor, TxtAction{.type = TxtAction::Type::REMOVE, .range = sel, .txt = editor.buffer.GetRange(sel)});
        } else {
          editor.cursor_a = cp.active; editor.cursor_b = cp.active;
        }
        _EdDo(editor, TxtAction{.type = TxtAction::Type::INSERT, .range = {editor.cursor_a, editor.cursor_a}, .txt = lines[i]});
        updated[i] = {editor.cursor_a, editor.cursor_a};
        _EdShiftCursorsPast(updated, i + 1, old_to, editor.cursor_a);
      }
      editor.cursor_a = updated[0].active; editor.cursor_b = updated[0].anchor;
      editor.extra_cursors.assign(updated.begin() + 1, updated.end());
      _EdInvalidateSrc(editor);
      _EdFocusCursor(editor);
    } else {
      // Line count doesn't match cursor count — paste full text at every cursor
      editor.Insert(clip_str);
    }
  } else {
    editor.Insert(clip_str);
  }
}

static
auto _EdCopy(Editor &editor) -> void
{
  if (!editor.extra_cursors.empty()) {
    // Multi-cursor copy: collect text from all selections in document order
    auto all = editor.GetAllCursors();
    std::string combined;
    for (size_t i = 0; i < all.size(); i++) {
      BufferRange range = {all[i].active, all[i].anchor};
      if (range.from > range.to) std::swap(range.from, range.to);
      if (Buffer::CursorsEqual(all[i].active, all[i].anchor)) {
        range = editor.buffer.GetLineRange(all[i].active.line);
      }
      if (i > 0) combined += '\n';
      combined += editor.buffer.GetRange(range);
    }
    SDL_SetClipboardText(combined.c_str());
    return;
  }

  BufferRange range = {editor.cursor_a, editor.cursor_b};
  if (Buffer::CursorsEqual(editor.cursor_a, editor.cursor_b)) {
    range = editor.buffer.GetLineRange(editor.cursor_a.line);
  }

  std::string data = editor.buffer.GetRange(range);
  SDL_SetClipboardText(data.c_str());
}

static
auto _EdCut(Editor &editor) -> void
{
  if (!editor.extra_cursors.empty()) {
    _EdCopy(editor);
    editor.Remove();
    return;
  }

  BufferRange range = {editor.cursor_a, editor.cursor_b};
  if (Buffer::CursorsEqual(editor.cursor_a, editor.cursor_b)) {
    range = editor.buffer.GetLineRange(editor.cursor_a.line);
  }

  std::string data = editor.buffer.GetRange(range);
  SDL_SetClipboardText(data.c_str());

  TxtAction edit = {};
  if (range.from > range.to) std::swap(range.from, range.to);
  edit.range = range;
  edit.type = TxtAction::Type::REMOVE;
  edit.txt = data;
  _EdDo(editor, edit);
  _EdStage(editor);  // the cut is its own undo step, apart from what's typed next
}

static
auto _EdWordStart(Editor &editor) -> int
{
  const char *line = editor.buffer.lines[editor.cursor_a.line].data.c_str();
  int col = editor.cursor_a.column;
  while (col > 0 && (isalnum((unsigned char)line[col-1]) || line[col-1] == '_'))
    col--;
  return col;
}

// The lines a selection covers, first and last; one that ends at the start
// of a line doesn't take that line in. Without a selection, the cursor's.
static
auto _EdSelectedLines(const Editor &editor) -> std::pair<I32, I32>
{
  BufferCurs from = editor.cursor_b, to = editor.cursor_a;
  if (from > to) std::swap(from, to);
  I32 last = to.line;
  if (to.column == 0 && last > from.line) last--;
  return {from.line, last};
}

// Replaces lines [first, last] with `lines` (one string each) and selects
// them whole, so a second Tab or Shift+Tab acts on the same lines.
static
auto _EdReplaceSelectedLines(Editor &editor, I32 first, I32 last, const std::vector<std::string> &lines) -> void
{
  bool to_end = last + 1 >= (I32)editor.buffer.lines.size();
  std::string text;
  for (const std::string &line : lines) text += line + "\n";
  if (to_end) text.pop_back();  // the last line has no line break to keep
  editor.ReplaceLines(first, last + 1, text);
  editor.cursor_b = {first, 0};
  editor.cursor_a = to_end ? BufferCurs{last, editor.buffer.LineLength(last)} : BufferCurs{last + 1, 0};
}

static
auto _EdIndentUnit(const Editor &editor) -> std::string
{
  return editor.doc_info.indent_style == DocIndentStyle::SPACES ? std::string(editor.doc_info.indent_size, ' ') : "\t";
}

// Shift+Tab: one level of indentation off the selected lines (the cursor's,
// without a selection).
static
auto _EdUntab(Editor &editor) -> void
{
  if (!editor.extra_cursors.empty()) return;
  bool had_selection = !editor.buffer.CursorsEqual(editor.cursor_a, editor.cursor_b);
  auto [first, last] = _EdSelectedLines(editor);
  std::vector<std::string> lines;
  int removed_on_cursor_line = 0;
  for (I32 l = first; l <= last; l++) {
    std::string line = editor.buffer.lines[l].data;
    size_t n = 0;
    if (!line.empty() && line[0] == '\t') {
      n = 1;
    } else {
      while (n < line.size() && n < (size_t)editor.doc_info.indent_size && line[n] == ' ') n++;
    }
    if (l == editor.cursor_a.line) removed_on_cursor_line = (int)n;
    lines.push_back(line.substr(n));
  }
  bool changed = false;
  for (I32 l = first; l <= last; l++) changed |= lines[l - first] != editor.buffer.lines[l].data;
  if (!changed) return;
  if (had_selection) {
    _EdReplaceSelectedLines(editor, first, last, lines);
  } else {
    BufferCurs cursor = editor.cursor_a;
    _EdReplaceSelectedLines(editor, first, last, lines);
    cursor.column = std::max(0, cursor.column - removed_on_cursor_line);
    editor.cursor_a = editor.cursor_b = cursor;
  }
}

// Tab: indentation at the cursor; over a selection of more than one line, a
// level more on each of those lines (not the selection replaced).
static
auto _EdTab(Editor &editor) -> void
{
  if (editor.extra_cursors.empty() && editor.cursor_a.line != editor.cursor_b.line) {
    auto [first, last] = _EdSelectedLines(editor);
    std::string unit = _EdIndentUnit(editor);
    std::vector<std::string> lines;
    for (I32 l = first; l <= last; l++) {
      const std::string &line = editor.buffer.lines[l].data;
      lines.push_back(line.empty() ? line : unit + line);
    }
    _EdReplaceSelectedLines(editor, first, last, lines);
    return;
  }
  if (editor.doc_info.indent_style == DocIndentStyle::SPACES) {
    I32 vcol = TabsVisualColumn(editor.buffer.lines[editor.cursor_a.line].data, editor.cursor_a.column, editor.res->tab_width);
    I32 count = editor.doc_info.indent_size - (vcol % editor.doc_info.indent_size);

    while (count--)
      editor.Insert(" ");
  } else {
    editor.Insert("\t");
  }
}

static
void _EdSkipWord(Buffer &buffer, BufferCurs &cursor, I32 dir)
{
  int c;

  if (dir < 0)
    buffer.TryMoveCursor(cursor, dir, 0);

  while ((c = buffer.GetChar(cursor), c != '\n' && std::isspace(c)))
    if (!buffer.TryMoveCursor(cursor, dir, 0))
      break;

  while ((c = buffer.GetChar(cursor), !std::isspace(c)))
    if (!buffer.TryMoveCursor(cursor, dir, 0))
      break;

  if (dir < 0 && std::isspace(buffer.GetChar(cursor)))
    cursor = buffer.MoveCursor(cursor, -dir, 0);
}

static
void _EdSkipParagraph(Buffer &buffer, BufferCurs &cursor, I32 dir)
{
  // Locate empty line
  while (cursor.line >= 0 && cursor.line < (IZ)buffer.lines.size()) {
    cursor.line += dir;
    if (cursor.line < 0 || cursor.line >= (IZ)buffer.lines.size())
      break;
    if (buffer.lines[cursor.line].length == 0)
      break;
  }

  if (cursor.line <= 0) {
    cursor.column = 0;
    cursor.line = 0;
  }

  if (cursor.line >= (IZ)buffer.lines.size()) {
    cursor = buffer.GetEndCursor();
  }

}

static
bool _IsWordChar(int c) {
  return std::isalnum((unsigned char)c) || c == '_';
}

static
void _EdSelectWordAt(const Buffer &buffer, BufferCurs cursor, BufferCurs &out_start, BufferCurs &out_end)
{
  cursor = buffer.SanitizeCursor(cursor);
  int current_c = buffer.GetChar(cursor);
  bool is_word = _IsWordChar(current_c);

  out_start = cursor;
  while (out_start.column > 0) {
    BufferCurs prev = buffer.MoveCursor(out_start, -1, 0);
    if (prev.line != out_start.line) break;
    int c = buffer.GetChar(prev);
    if (_IsWordChar(c) != is_word) break;
    out_start = prev;
  }

  out_end = cursor;
  int line_len = buffer.LineLength(out_end.line);
  while (out_end.column < line_len) {
    int c = buffer.GetChar(out_end);
    if (_IsWordChar(c) != is_word) break;
    BufferCurs next = buffer.MoveCursor(out_end, 1, 0);
    if (next.line != out_end.line) {
      out_end = BufferCurs{ out_end.line, line_len };
      break;
    }
    out_end = next;
  }
}

static
void _EdSelectAll(Editor &editor)
{
  editor.cursor_a = editor.buffer.GetWholeRange().from;
  editor.cursor_b = editor.buffer.GetWholeRange().to;
}

// opinionated (:
static
auto _EdNormalizeDocInfo(DocInfo &info) -> void
{
  if (info.indent_style == DocIndentStyle::UNKNOWN) {
    info.indent_size = 4;
    info.indent_style = DocIndentStyle::SPACES;
  }

  if (info.line_ending == DocLineEndings::UNKNOWN) {
    info.line_ending = DocLineEndings::CRLF;
  }
}

// Sees whether a file just loaded (`bytes` on disk) is large, and if so lets
// go of what would work on all of it: the language extension (a tree-sitter
// parse of the whole text on open and on every edit) and markdown tables.
static
auto _EdCheckLargeFile(Editor &editor, U64 bytes) -> void
{
  bool large = editor.large_file_threshold > 0 && bytes > editor.large_file_threshold;
  for (UZ l = 0; !large && l < editor.buffer.lines.size(); l++) {
    large = editor.buffer.lines[l].data.size() > Editor::LONG_LINE_THRESHOLD;
  }
  editor.is_large_file = large;
  if (!large) return;
  editor.ext_state = Box<ExtensionState>();
  editor.extension = nullptr;
  editor.is_markdown = false;
}

static
void _EdSwapLines(Editor &editor, I32 lineA, I32 lineB) {
  // Gather ranges and text
  BufferRange rangeA = editor.buffer.GetLineRangeInside(lineA);
  BufferRange rangeB = editor.buffer.GetLineRangeInside(lineB);
  std::string textA = editor.buffer.GetRange(rangeA);
  std::string textB = editor.buffer.GetRange(rangeB);

  // Batch the swap
  _EdStage(editor);

  // Replace lineB with textA
  _EdDo(editor, {
    .type = TxtAction::Type::REMOVE,
    .range = rangeB,
    .txt = textB
  });
  _EdDo(editor, {
    .type = TxtAction::Type::INSERT,
    .range = rangeB,
    .txt = textA
  });

  // Replace lineA with textB
  _EdDo(editor, {
    .type = TxtAction::Type::REMOVE,
    .range = rangeA,
    .txt = textA
  });
  _EdDo(editor, {
    .type = TxtAction::Type::INSERT,
    .range = rangeA,
    .txt = textB,
  });
}


// Shows the editor's file as hex, in place of any text: nothing to edit or
// save, and nothing for a language server or the gutter to look at.
static
void _EdShowHex(Editor &editor)
{
  editor.can_show_table = false;
  editor.is_markdown = false;
  editor.is_dirty = false;
  editor.enable_completions = false;
  auto hex = Box<HexView>::Make();
  hex->Open(editor.file_target.filename);
  editor.content_view = std::move(hex);
}

Editor::Editor(LspService &lsp, HighlightScopes &highlights, ResourcePack &resources, ExtensionRegistry &ext_registry)
  : lsp_service(lsp), hl(highlights), res(&resources)
{
  this->completions_debounce = std::chrono::system_clock::now();
  this->cursor_a = {};
  this->cursor_b = {};
  this->target_scroll = 0;
  this->target_scroll_x = 0;
  this->view = {};
  this->rect = {};
  this->doc_info = {};
  _EdNormalizeDocInfo(doc_info);
  this->is_dirty = false;
  this->is_hovered = false;
  this->is_focused = false;
  this->file_target.is_file = false;
  this->can_show_table = false;
  this->is_markdown = false;
  this->extension = ext_registry.fallback;
  if (this->extension) {
    auto doc = _EdMakeDocInfo(*this);
    this->ext_state = this->extension->CreateState(doc);
  }
  if (apply_default_settings) apply_default_settings(*this);
}

Editor::Editor(LspService &lsp, HighlightScopes &highlights, ResourcePack &resources, ExtensionRegistry &ext_registry, std::string_view filename, std::optional<std::string_view> contents)
  : Editor(lsp, highlights, resources, ext_registry)
{
  this->file_target.is_file = true;
  this->file_target.filename = filename;

  // Re-resolve extension now that we have a filename
  this->extension = ext_registry.FindByPath(filename);
  if (this->extension) {
    auto doc = _EdMakeDocInfo(*this);
    this->ext_state = this->extension->CreateState(doc);
  }

  std::string ext = std::filesystem::path(filename).extension().string();
  static auto is_img = [](std::string_view ext_str) -> bool {
    std::string s(ext_str);
    for (char &c : s) c = (char)tolower((unsigned char)c);
    return s == ".png" || s == ".jpg" || s == ".jpeg" || s == ".gif" ||
           s == ".webp" || s == ".bmp" || s == ".ico" || s == ".tga" ||
           s == ".tiff" || s == ".tif" || s == ".svg";
  };
  if (is_img(ext)) {
    this->is_dirty = false;
    this->enable_completions = false;
    auto image = Box<ImageView>::Make();
    image->Open(*this, resources, filename);
    this->content_view = std::move(image);
    return;
  }

  if (ext == ".csv" || ext == ".tsv") {
    this->can_show_table = true;
  }
  if (ext == ".md" || ext == ".markdown") {
    this->is_markdown = true;
  }

  std::optional<std::string> file;
  if (contents.has_value()) {
    file = contents;
    // Given text (restored unsaved work, a save-as): the disk's own version
    // is what later changes are measured against.
    DiskRecordPath(this->disk, this->file_target.filename);
  } else {
    // Binary by its head: shown as hex, without reading it whole.
    std::optional<std::vector<U8>> head = FS::ReadFileRange(filename, 0, DOC_SNIFF_BYTES);
    if (head && DocIsBinary({(const char *)head->data(), head->size()})) {
      _EdShowHex(*this);
      return;
    }
    // Stamped before reading: a write in between shows as a change later.
    std::optional<FS::FileStamp> stamp = DiskStampOf(filename);
    Doctor::Profile("Editor::LoadFile", [&]{
      file = FS::ReadRawFileString(filename);
    });
    DiskRecordBytes(this->disk, file ? stamp : std::nullopt, file.value_or(""));
  }

  if (!file.has_value()) {
    Doctor::LogInfo("File does not exist, creating new buffer: %.*s", (int)filename.size(), filename.data());
    file = "";
  }

  this->doc_info = DocDetect(*file);
  if (this->doc_info.type == DocType::BINARY) {  // past the head
    _EdShowHex(*this);
    return;
  }

  _EdNormalizeDocInfo(this->doc_info);
  std::string conv_str = DocConvToStr(*file, DocConvDir::READ, this->doc_info);
  if (doc_info_override) doc_info_override(filename, this->doc_info);  // after reading: it is for editing and saving
  if (ext == ".diff") {
    try {
      auto diff = DiffParse(conv_str);
      auto [buf, ds] = DiffVisualize(diff);
      this->is_diff = true;
      this->buffer = std::move(buf);
      this->diff_segments = ds;
    } catch(const std::exception &e) {
      std::throw_with_nested(std::runtime_error(std::string("Couldn't open diff: ") + e.what()));
    }
  } else {
    this->buffer.Insert({}, conv_str);
    _EdCheckLargeFile(*this, file->size());

    // didOpen before anything else about the file: _EdInvalidateSrc sends a
    // didChange, which rust-analyzer drops for a file it wasn't told is open
    // (and then never analyzes it).
    if (LspClient *lsp_client = this->GetLSP()) {
      lsp_client->SendOpenFile({
        .path = filename,
        .file = conv_str
      });
    }
    _EdInvalidateSrc(*this);
    is_dirty = false;
    enable_completions = false;
    this->RefreshGitBaseline();
    this->UpdateGutterDiff();
  }
}

bool Editor::Save(SaveBy by)
{
  if (this->file_target.is_file && !this->IsHex()) {
    auto text = RefCnt<const std::string>::Make(buffer.GetRange(buffer.GetWholeRange()));
    std::string buf_conv = DocConvToStr(*text, DocConvDir::WRITE, this->doc_info);
    bool existed = FS::GetFileModTime(this->file_target.filename).has_value();
    if (!FS::WriteRawFile(this->file_target.filename, {(U8*)buf_conv.data(), buf_conv.size()})) {
      return false;
    }
    this->is_dirty = false;
    DiskRecordBytes(this->disk, DiskStampOf(this->file_target.filename), buf_conv);
    this->disk_notice = DiskNotice::NONE;
    if (!existed) this->Raise(EditorEvent::Kind::CreatedFile);
    if (by == SaveBy::USER) {
      this->events.push_back({EditorEvent::Kind::Saved, this->file_target.filename,
                              RefCnt<const std::string>::Make(std::move(buf_conv))});
    }
    if (LspClient *lsp_client = this->GetLSP()) {
      lsp_client->SendSaveFile({.path = this->file_target.filename, .file = *text});
    }
    if (this->git_repo_root.empty()) {
      this->git_baseline_text = text;
      this->has_git_baseline = true;
    }
    this->gutter_diff_dirty = true;
    this->UpdateGutterDiff();

    if (this->extension && this->ext_state) {
      auto doc = _EdMakeDocInfo(*this);
      this->extension->OnBufferSave(*this->ext_state, doc);
    }
    if (this->on_document_saved && this->file_target.is_file && !this->file_target.filename.empty()) {
      this->on_document_saved(this->file_target.filename);
    }
    return true;
  }
  return false;
}

void Editor::UseResources(ResourcePack &resources)
{
  this->res = &resources;
  if (this->content_view) this->content_view->UseResources(resources);
  if (this->merge_view) {
    this->merge_view->current.UseResources(resources);
    this->merge_view->incoming.UseResources(resources);
  }
}

Editor::~Editor()
{
  // Their answers would be written into this editor.
  this->lsp_service.CancelRequests(this);

  if (this->review && !this->review->finished && this->review->on_finish) {
    this->review->finished = true;
    this->review->on_finish(ReviewOutcome::CLOSED, "");
  }

  if (this->file_target.is_file) {
    LspClient *lsp_client = this->GetLSP();  // none for a large file or a hex tab: never opened there
    if (lsp_client) {
      lsp_client->SendCloseFile({
        .path = this->file_target.filename,
      });
    }
  }

  if (this->extension && this->ext_state) {
    auto doc = _EdMakeDocInfo(*this);
    this->extension->OnBufferClose(*this->ext_state, doc);
  }
}

// A press on a scrollbar, and the drag it starts: they scroll at once, not
// eased like the wheel.
static
auto _EdScrollbarEvent(Editor &editor, SDL_Event &event) -> bool
{
  Scrollbar *bars[] = {&editor.vscrollbar, &editor.hscrollbar};
  auto scroll_to = [&](Scrollbar *bar, F32 offset) {
    if (bar == &editor.vscrollbar) {
      editor.view.scroll = editor.target_scroll = offset;
    } else {
      editor.view.scroll_x = editor.target_scroll_x = offset;
    }
  };
  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
    if (event.button.button != SDL_BUTTON_LEFT || !editor.is_hovered) return false;
    for (Scrollbar *bar : bars) {
      F32 offset = 0;
      if (bar->Press(event.button.x, event.button.y, &offset)) {
        scroll_to(bar, offset);
        return true;
      }
    }
    return false;
  case SDL_EVENT_MOUSE_MOTION:
    for (Scrollbar *bar : bars) {
      if (bar->Dragging()) {
        scroll_to(bar, bar->DragTo(event.motion.x, event.motion.y));
        return true;
      }
    }
    return false;
  case SDL_EVENT_MOUSE_BUTTON_UP:
    for (Scrollbar *bar : bars) {
      if (bar->Dragging()) {
        bar->Release();
        return true;
      }
    }
    return false;
  default:
    return false;
  }
}

bool Editor::Event(SDL_Event &event, ResourcePack &resources)
{
  if (this->merge_view) {
    MergeView::Input input = this->merge_view->Event(*this, event);
    if (input == MergeView::Input::CLOSE) {
      this->CloseMergeView();
      return true;
    }
    if (input == MergeView::Input::HANDLED) return true;
  }

  // The view handles its own input; keys mustn't edit the hidden text.
  if (this->content_view) {
    return this->content_view->Event(*this, event, resources);
  }

  if (_EdScrollbarEvent(*this, event)) return true;

  if (this->vim_mode && this->is_focused) {
    if (VimEngine::Event(*this, event, resources)) {
      _EdFocusCursor(*this);
      return true;
    }
  }

  switch (event.type) {
  case SDL_EVENT_KEY_UP:
    this->is_selecting = event.key.mod & SDL_KMOD_SHIFT;
    break;
  case SDL_EVENT_KEY_DOWN:
    if (!is_focused)
      return false;

    this->is_selecting = event.key.mod & SDL_KMOD_SHIFT;

    if (!ghost.Empty() && !(event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI))) {
      if (event.key.key == SDLK_TAB) {
        _EdStage(*this);
        AcceptGhostText();
        return true;
      } else if (event.key.key == SDLK_ESCAPE) {
        ghost.Clear();
        return true;
      } else if (event.key.key == SDLK_RIGHT && ghost.At(cursor_a) && !this->is_selecting) {
        _EdStage(*this);
        AcceptGhostText();
        return true;
      }
    }

    if (enable_completions && !(event.key.mod & SDL_KMOD_CTRL)) {
      auto comp_list = GetCompletions();
      if (!comp_list.empty()) {
        int count = (int)std::min(comp_list.size(), (size_t)11);
        if (event.key.key == SDLK_DOWN) {
          completion_selected = (completion_selected + 1) % count;
          return true;
        } else if (event.key.key == SDLK_UP) {
          completion_selected = (completion_selected - 1 + count) % count;
          return true;
        } else if (event.key.key == SDLK_TAB || event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER) {
          AcceptCompletion(completion_selected);
          return true;
        } else if (event.key.key == SDLK_ESCAPE) {
          enable_completions = false;
          completion_selected = 0;
          return true;
        }
      }
    }

    if (event.key.key == SDLK_ESCAPE && !extra_cursors.empty()) {
      CollapseToSingleCursor();
      return true;
    }

    if (this->show_hover && !(event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI))) {
      if (event.key.key == SDLK_ESCAPE) {
        this->show_hover = false;
        return true;
      }
    }

    if (this->show_signature_help && !(event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI))) {
      if (event.key.key == SDLK_ESCAPE) {
        this->show_signature_help = false;
        return true;
      }
    }

    if (event.key.mod & SDL_KMOD_CTRL) {
      if (event.key.key == SDLK_SPACE) {
        ghost.Ask();
        last_edit_time = 0; // Trigger immediately
        return true;
      } else if (event.key.key == SDLK_V) {
        Paste();
        return true;
      } else if (event.key.key == SDLK_LEFT) {
        _EdStage(*this);
        if (!extra_cursors.empty()) {
          auto all = GetAllCursors();
          for (auto &cp : all) {
            _EdSkipWord(buffer, cp.active, -1);
            if (!this->is_selecting) cp.anchor = cp.active;
          }
          cursor_a = all[0].active;
          cursor_b = all[0].anchor;
          extra_cursors.assign(all.begin() + 1, all.end());
          MergeCursors();
        } else {
          _EdSkipWord(buffer, cursor_a, -1);
          if (!this->is_selecting) {
            cursor_b = cursor_a;
          }
        }
        _EdFocusCursor(*this);
        return true;
      } else if (event.key.key == SDLK_RIGHT) {
        _EdStage(*this);
        if (!extra_cursors.empty()) {
          auto all = GetAllCursors();
          for (auto &cp : all) {
            _EdSkipWord(buffer, cp.active, 1);
            if (!this->is_selecting) cp.anchor = cp.active;
          }
          cursor_a = all[0].active;
          cursor_b = all[0].anchor;
          extra_cursors.assign(all.begin() + 1, all.end());
          MergeCursors();
        } else {
          _EdSkipWord(buffer, cursor_a, 1);
          if (!this->is_selecting) {
            cursor_b = cursor_a;
          }
        }
        _EdFocusCursor(*this);
        return true;
      } else if (event.key.key == SDLK_UP && (event.key.mod & SDL_KMOD_ALT)) {
        // Ctrl+Alt+Up: add cursor on line above
        if (cursor_a.line > 0) {
          BufferCurs added = MoveVertically(cursor_a, -1);
          extra_cursors.push_back({added, added});
          MergeCursors();
        }
        return true;
      } else if (event.key.key == SDLK_DOWN && (event.key.mod & SDL_KMOD_ALT)) {
        // Ctrl+Alt+Down: add cursor on line below
        if (cursor_a.line + 1 < (int)buffer.lines.size()) {
          BufferCurs added = MoveVertically(cursor_a, 1);
          extra_cursors.push_back({added, added});
          MergeCursors();
        }
        return true;
      } else if (event.key.key == SDLK_UP) {
        _EdStage(*this);
        if (!extra_cursors.empty()) CollapseToSingleCursor();
        _EdSkipParagraph(buffer, cursor_a, -1);
        if (!this->is_selecting) {
          cursor_b = cursor_a;
        }
        _EdFocusCursor(*this);
        return true;
      } else if (event.key.key == SDLK_DOWN) {
        _EdStage(*this);
        if (!extra_cursors.empty()) CollapseToSingleCursor();
        _EdSkipParagraph(buffer, cursor_a, 1);
        if (!this->is_selecting) {
          cursor_b = cursor_a;
        }
        _EdFocusCursor(*this);
        return true;
      } else if (event.key.key == SDLK_BACKSPACE || event.key.key == SDLK_DELETE) {
        // Ctrl+Backspace / Ctrl+Delete: the word before or after each cursor
        // (or the selection, as it is).
        I32 dir = event.key.key == SDLK_BACKSPACE ? -1 : 1;
        auto all = GetAllCursors();
        for (auto &cp : all) {
          if (!buffer.CursorsEqual(cp.active, cp.anchor)) continue;
          _EdSkipWord(buffer, cp.anchor, dir);
          // At a line's edge the word skip stays put: take the line break.
          if (buffer.CursorsEqual(cp.active, cp.anchor)) cp.anchor = buffer.MoveCursor(cp.active, dir, 0);
        }
        // A cursor with nothing to take (the file's start or end) would make
        // Remove() fall back to a single-character Backspace: leave it out.
        all.erase(std::remove_if(all.begin(), all.end(),
                                 [&](const CursorPair &cp) { return buffer.CursorsEqual(cp.active, cp.anchor); }),
                  all.end());
        if (all.empty()) return true;
        cursor_a = all[0].active;
        cursor_b = all[0].anchor;
        extra_cursors.assign(all.begin() + 1, all.end());
        Remove();
        return true;
      } else if (event.key.key == SDLK_C) {
        Copy();
        return true;
      } else if (event.key.key == SDLK_X) {
        Cut();
        return true;
      } else if (event.key.key == SDLK_A) {
        SelectAll();
        return true;
      } else if (event.key.key == SDLK_HOME) {
        _EdStage(*this);
        cursor_a = {0, 0};
        if (!is_selecting) cursor_b = cursor_a;
        _EdFocusCursor(*this);
        return true;
      } else if (event.key.key == SDLK_END) {
        _EdStage(*this);
        cursor_a = buffer.GetEndCursor();
        if (!is_selecting) cursor_b = cursor_a;
        _EdFocusCursor(*this);
        return true;
      } else if (event.key.key == SDLK_L && (event.key.mod & SDL_KMOD_SHIFT)) {
        // Ctrl+Shift+L: select all occurrences
        _EdStage(*this);
        if (buffer.CursorsEqual(cursor_a, cursor_b)) {
          _EdSelectWordAt(buffer, cursor_a, cursor_b, cursor_a);
        }
        BufferRange sel = {cursor_b, cursor_a};
        if (sel.from > sel.to) std::swap(sel.from, sel.to);
        std::string selected = buffer.GetRange(sel);
        if (!selected.empty()) {
          extra_cursors.clear();
          for (int l = 0; l < (int)buffer.lines.size(); l++) {
            std::string_view line_text(buffer.lines[l].data.c_str(), buffer.lines[l].data.size());
            size_t pos = 0;
            while ((pos = line_text.find(selected, pos)) != std::string_view::npos) {
              BufferCurs match_start{l, (int)pos};
              BufferCurs match_end{l, (int)(pos + selected.length())};
              if (!(match_start == sel.from && match_end == sel.to)) {
                extra_cursors.push_back({match_end, match_start});
              }
              pos += selected.length();
            }
          }
          MergeCursors();
        }
        _EdFocusCursor(*this);
        return true;
      } else if (event.key.key == SDLK_L) {
        _EdStage(*this);
        // If no existing line selection or cursor_b is not at a line start, start fresh
        if (cursor_b.column != 0 || buffer.CursorsEqual(cursor_a, cursor_b)) {
          cursor_b = {cursor_a.line, 0};
        }
        // Extend selection by one line
        int target_line = cursor_a.line;
        // If cursor_a is already past cursor_b, extend from cursor_a's line
        if (cursor_a > cursor_b) {
          target_line = cursor_a.line;
          // If cursor_a is already at a line start (from previous Ctrl+L), go one more
          if (cursor_a.column == 0 && cursor_a.line > cursor_b.line)
            target_line = cursor_a.line;
        }
        if (target_line + 1 < (int)buffer.lines.size()) {
          cursor_a = {target_line + 1, 0};
        } else {
          cursor_a = {target_line, buffer.LineLength(target_line)};
        }
        _EdFocusCursor(*this);
        return true;
      } else if (event.key.key == SDLK_D) {
        _EdStage(*this);
        if (buffer.CursorsEqual(cursor_a, cursor_b) && extra_cursors.empty()) {
          // No selection and no extra cursors: select word at cursor
          _EdSelectWordAt(buffer, cursor_a, cursor_b, cursor_a);
        } else {
          // Selection exists: find next occurrence and add as extra cursor
          // Determine the selected text from the primary cursor
          BufferRange sel = {cursor_b, cursor_a};
          if (sel.from > sel.to) std::swap(sel.from, sel.to);
          std::string selected = buffer.GetRange(sel);

          // Search from the end of the last cursor's selection
          auto all = GetAllCursors();
          BufferCurs search_from = {0, 0};
          for (const auto &cp : all) {
            BufferCurs cp_max = std::max(cp.active, cp.anchor);
            if (cp_max > search_from) search_from = cp_max;
          }

          // Search forward from end of last selection
          for (int l = search_from.line; l < (int)buffer.lines.size(); l++) {
            std::string_view line_text(buffer.lines[l].data.c_str(), buffer.lines[l].data.size());
            size_t start_col = (l == search_from.line) ? (size_t)search_from.column : 0;
            size_t pos = line_text.find(selected, start_col);
            if (pos != std::string_view::npos) {
              extra_cursors.push_back({
                BufferCurs{l, (int)(pos + selected.length())},
                BufferCurs{l, (int)pos}
              });
              MergeCursors();
              break;
            }
          }
        }
        _EdFocusCursor(*this);
        return true;
      }
    } else if (event.key.mod & SDL_KMOD_ALT) {
      if (event.key.key == SDLK_UP) {
        _EdStage(*this);
        MoveLineUp();
        return true;
      } else if (event.key.key == SDLK_DOWN) {
        _EdStage(*this);
        MoveLineDown();
        return true;
      }
    } else {
      switch (event.key.key) {


      case SDLK_LEFT:      _EdStage(*this); MoveCursor(-1, 0); return true;
      case SDLK_RIGHT:     _EdStage(*this); MoveCursor( 1, 0); return true;
      case SDLK_UP:        _EdStage(*this); MoveCursor( 0,-1); return true;
      case SDLK_DOWN:      _EdStage(*this); MoveCursor( 0, 1); return true;
      case SDLK_HOME: {
        _EdStage(*this);
        auto ApplyHome = [&](BufferCurs &ca, BufferCurs &cb) {
          const char *line_data = buffer.lines[ca.line].data.c_str();
          int first_non_ws = 0;
          while (first_non_ws < (int)buffer.lines[ca.line].data.size() &&
                 (line_data[first_non_ws] == ' ' || line_data[first_non_ws] == '\t'))
            first_non_ws++;
          ca.column = (ca.column != first_non_ws) ? first_non_ws : 0;
          if (!is_selecting) cb = ca;
        };

        if (!extra_cursors.empty()) {
          auto all = GetAllCursors();
          for (auto &cp : all) {
            ApplyHome(cp.active, cp.anchor);
          }
          cursor_a = all[0].active;
          cursor_b = all[0].anchor;
          extra_cursors.assign(all.begin() + 1, all.end());
          MergeCursors();
        } else {
          ApplyHome(cursor_a, cursor_b);
        }
        _EdFocusCursor(*this);
        return true;
      }
      case SDLK_END: {
        _EdStage(*this);
        auto ApplyEnd = [&](BufferCurs &ca, BufferCurs &cb) {
          ca.column = buffer.LineLength(ca.line);
          if (!is_selecting) cb = ca;
        };

        if (!extra_cursors.empty()) {
          auto all = GetAllCursors();
          for (auto &cp : all) {
            ApplyEnd(cp.active, cp.anchor);
          }
          cursor_a = all[0].active;
          cursor_b = all[0].anchor;
          extra_cursors.assign(all.begin() + 1, all.end());
          MergeCursors();
        } else {
          ApplyEnd(cursor_a, cursor_b);
        }
        _EdFocusCursor(*this);
        return true;
      }
      case SDLK_DELETE: {
        _EdStage(*this);
        if (!buffer.CursorsEqual(cursor_a, cursor_b)) {
          BufferRange range = {cursor_a, cursor_b};
          if (range.from > range.to) std::swap(range.from, range.to);
          _EdDo(*this, TxtAction{.type = TxtAction::Type::REMOVE, .range = range, .txt = buffer.GetRange(range)});
        } else {
          BufferCurs next = buffer.MoveCursor(cursor_a, 1, 0);
          if (!buffer.CursorsEqual(cursor_a, next)) {
            BufferRange range = {cursor_a, next};
            _EdDo(*this, TxtAction{.type = TxtAction::Type::REMOVE, .range = range, .txt = buffer.GetRange(range)});
          }
        }
        return true;
      }
      case SDLK_PAGEUP: {
        _EdStage(*this);
        TTF_Font *font = resources.GetFont("font.code");
        F32 line_height = TTF_GetFontSize(font) * 1.5f;
        int page_lines = (int)(TextRect().h / line_height);
        if (page_lines < 1) page_lines = 1;
        MoveCursor(0, -page_lines);
        return true;
      }
      case SDLK_PAGEDOWN: {
        _EdStage(*this);
        TTF_Font *font = resources.GetFont("font.code");
        F32 line_height = TTF_GetFontSize(font) * 1.5f;
        int page_lines = (int)(TextRect().h / line_height);
        if (page_lines < 1) page_lines = 1;
        MoveCursor(0, page_lines);
        return true;
      }
      case SDLK_RETURN: {
        // The line's indentation up to the cursor carries over, in any file.
        // Brackets add a level only where the language is known (a server or
        // an extension), so plain text just keeps what it had.
        const char *line_data = buffer.lines[cursor_a.line].data.c_str();
        int col = cursor_a.column;
        std::string base_indent;
        for (int i = 0; i < col && (line_data[i] == ' ' || line_data[i] == '\t'); i++)
          base_indent += line_data[i];

        char prev = col > 0 ? line_data[col - 1] : 0;
        bool opens = (GetLSP() || this->extension) && (prev == '{' || prev == '(' || prev == '[');

        // Check if char after cursor is the matching closer
        char next = line_data[col];
        bool closes = opens && (
          (prev == '{' && next == '}') ||
          (prev == '(' && next == ')') ||
          (prev == '[' && next == ']'));

        std::string one_indent;
        if (doc_info.indent_style == DocIndentStyle::SPACES)
          one_indent = std::string(doc_info.indent_size, ' ');
        else
          one_indent = "\t";

        if (closes) {
          // Between matching pair: insert deeper line + baseline line
          Insert("\n" + base_indent + one_indent + "\n" + base_indent);
          // Move cursor back to the deeper line
          MoveCursor(0, -1);
          cursor_a.column = (int)(base_indent.size() + one_indent.size());
          cursor_b = cursor_a;
        } else if (opens) {
          Insert("\n" + base_indent + one_indent);
        } else {
          Insert("\n" + base_indent);
        }
        return true;
      }
      case SDLK_BACKSPACE:
        if (this->auto_close_pairs && buffer.CursorsEqual(cursor_a, cursor_b) && cursor_a.column > 0) {
          if (cursor_a.line < (int)buffer.lines.size()) {
            char prev_ch = buffer.lines[cursor_a.line].data.c_str()[cursor_a.column - 1];
            char next_ch = (cursor_a.column < (int)buffer.lines[cursor_a.line].data.size()) ? buffer.lines[cursor_a.line].data.c_str()[cursor_a.column] : 0;
            if ((prev_ch == '(' && next_ch == ')') ||
                (prev_ch == '[' && next_ch == ']') ||
                (prev_ch == '{' && next_ch == '}') ||
                (prev_ch == '"' && next_ch == '"') ||
                (prev_ch == '\'' && next_ch == '\'') ||
                (prev_ch == '`' && next_ch == '`')) {
              _EdStage(*this);
              BufferRange pair_range = { { cursor_a.line, cursor_a.column - 1 }, { cursor_a.line, cursor_a.column + 1 } };
              _EdDo(*this, TxtAction{ .type = TxtAction::Type::REMOVE, .range = pair_range, .txt = buffer.GetRange(pair_range) });
              return true;
            }
          }
        }
        _EdStage(*this);
        Remove();
        return true;
      case SDLK_TAB:
        if (event.key.mod & SDL_KMOD_SHIFT) _EdUntab(*this);
        else _EdTab(*this);
        return true;
      }
    }
    break;
  case SDL_EVENT_TEXT_EDITING:
    // IME composition update: show the composing text at the caret (not yet in
    // the buffer). It commits as SDL_EVENT_TEXT_INPUT; an empty string clears it.
    if (!is_focused)
      return false;
    this->ime_preedit = event.edit.text ? event.edit.text : "";
    return true;
  case SDL_EVENT_TEXT_INPUT:
    if (!is_focused)
      return false;
    if (SDL_GetModState() & (SDL_KMOD_CTRL | SDL_KMOD_GUI))
      return false;
    this->ime_preedit.clear();  // composition committed

    if (this->auto_close_pairs && strlen(event.text.text) == 1) {
      char ch = event.text.text[0];
      bool has_selection = !buffer.CursorsEqual(cursor_a, cursor_b);

      // 1. Skip over closing character if already present at cursor
      if (!has_selection && (ch == ')' || ch == ']' || ch == '}' || ch == '"' || ch == '\'' || ch == '`')) {
        if (cursor_a.line < (int)buffer.lines.size() && cursor_a.column < (int)buffer.lines[cursor_a.line].data.size()) {
          char next_ch = buffer.lines[cursor_a.line].data.c_str()[cursor_a.column];
          if (next_ch == ch) {
            _EdStage(*this);
            MoveCursor(1, 0);
            cursor_b = cursor_a;
            return true;
          }
        }
      }

      // 2. Open brackets
      if (ch == '(' || ch == '[' || ch == '{') {
        char close_ch = (ch == '(' ? ')' : (ch == '[' ? ']' : '}'));
        _EdStage(*this);
        if (has_selection) {
          BufferRange sel = { cursor_b, cursor_a };
          if (sel.from > sel.to) std::swap(sel.from, sel.to);
          std::string sel_text = buffer.GetRange(sel);
          std::string wrapped = std::string(1, ch) + sel_text + close_ch;
          Insert(wrapped);
        } else {
          std::string pair = std::string(1, ch) + close_ch;
          Insert(pair);
          MoveCursor(-1, 0);
          cursor_b = cursor_a;
        }
        return true;
      }

      // 3. Quotes
      if (ch == '"' || ch == '\'' || ch == '`') {
        if (ch == '\'' && (!this->extension || this->is_markdown)) {
          // Do not auto-close apostrophes in text files
        } else {
          _EdStage(*this);
          if (has_selection) {
            BufferRange sel = { cursor_b, cursor_a };
            if (sel.from > sel.to) std::swap(sel.from, sel.to);
            std::string sel_text = buffer.GetRange(sel);
            std::string wrapped = std::string(1, ch) + sel_text + ch;
            Insert(wrapped);
          } else {
            std::string pair = std::string(2, ch);
            Insert(pair);
            MoveCursor(-1, 0);
            cursor_b = cursor_a;
          }
          return true;
        }
      }
    }

    Insert(event.text.text);
    return true;
  case SDL_EVENT_MOUSE_MOTION:
    this->hover_pos = {event.motion.x, event.motion.y};
    if (event.motion.state & SDL_BUTTON_LMASK && this->is_focused && !this->IsTableShown()) {
      auto vi = _EdGetViewInfo(*this);
      auto result = vi.Map(resources, {event.motion.x, event.motion.y});
      
      if ((SDL_GetModState() & SDL_KMOD_ALT) && (SDL_GetModState() & SDL_KMOD_SHIFT)) {
        this->extra_cursors.clear();
        BufferCurs anchor = this->buffer.SanitizeCursor(this->box_anchor);
        int min_line = std::min(anchor.line, result.cursor.line);
        int max_line = std::max(anchor.line, result.cursor.line);
        // The box's edges are columns as drawn: with tabs, a character index
        // lands at a different place on each line.
        I32 tab_width = this->res->tab_width;
        I32 anchor_vcol = TabsVisualColumn(this->buffer.lines[anchor.line].data, anchor.column, tab_width);
        I32 target_vcol = TabsVisualColumn(this->buffer.lines[result.cursor.line].data, result.cursor.column, tab_width);

        for (int l = min_line; l <= max_line; l++) {
          const std::string &data = this->buffer.lines[l].data;
          BufferCurs from = {l, TabsColumnAtVisual(data, anchor_vcol, tab_width)};
          BufferCurs to = {l, TabsColumnAtVisual(data, target_vcol, tab_width)};
          if (l == result.cursor.line) {
            this->cursor_a = to;
            this->cursor_b = from;
          } else {
            this->extra_cursors.push_back({to, from});
          }
        }
      } else {
        this->extra_cursors.clear();
        this->cursor_a = result.cursor;
      }
      _EdFocusCursor(*this);
    }

    if (!is_hovered)
      return false;

    return true;
  case SDL_EVENT_MOUSE_WHEEL:
    if (!is_hovered)
      return false;

    {
      F32 hscroll = event.wheel.x;
      if (event.wheel.y != 0 && (SDL_GetModState() & SDL_KMOD_SHIFT)) {
        hscroll = event.wheel.y;
      }
      if (hscroll != 0) {
        target_scroll_x -= hscroll * 100;
        if (target_scroll_x < 0) target_scroll_x = 0;
        auto vi = _EdGetViewInfo(*this);
        F32 max_sx = vi.MaxScrollX(resources);
        if (target_scroll_x > max_sx) target_scroll_x = max_sx;
      }

      if (!(SDL_GetModState() & SDL_KMOD_SHIFT)) {
        target_scroll -= event.wheel.y * 100;
        auto vi = _EdGetViewInfo(*this);
        target_scroll = Math::Clamp(target_scroll, 0.0f, vi.MaxScrollY(resources));
      }
    }
    return true;
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (!this->is_dragging)
      return false;

    this->is_dragging = false;
    return true;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
    if (!is_hovered)
      return false;

    this->is_dragging = true;
    this->is_focused = true;
    if (event.button.button == SDL_BUTTON_LEFT) {
      if (this->ClickScopeBars(event.button.x, event.button.y)) {
        this->is_dragging = false;
        return true;
      }
      for (const ReviewHit &hit : this->review_hits) {
        const Rect &r = hit.rect;
        F32 mx = event.button.x, my = event.button.y;
        if (mx < r.x || mx >= r.x + r.w || my < r.y || my >= r.y + r.h) continue;
        this->is_dragging = false;
        // Resolving shifts the hunks, so every hit is stale until the next
        // Draw; a second click in the same frame must not resolve whatever
        // moved into the same index.
        ReviewHit clicked = hit;
        this->review_hits.clear();
        switch (clicked.action) {
        case ReviewAction::RESOLVE_HUNK: ResolveHunkAt(clicked.hunk, clicked.choice); break;
        case ReviewAction::SAVE:         FinishReview(true); break;
        case ReviewAction::DISCARD:      FinishReview(false); break;
        }
        return true;
      }

      auto vi = _EdGetViewInfo(*this);

      // Check if click is in the gutter area (left of the border line)
      // GetDrawInfo needs ResourcePack, use the resources parameter
      {
        // Compute gutter boundary from font metrics
        char last_number[32] = { 0 };
        snprintf(last_number, 32, "%03d\n", (int)buffer.lines.size());
        TTF_Font *font = resources.GetFont("font.code");
        F32 number_w = GetTextSize(resources, "font.code", last_number).x;  // no font: 8 px per byte
        F32 gutter_right = rect.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + number_w + LINE_NUMBER_PADDING * 3;

        if (event.button.x < gutter_right && event.button.x >= rect.x) {
          F32 line_height = (font ? TTF_GetFontSize(font) : 16.0f) * 1.5f;
          I32 clicked_line = (I32)std::floor((event.button.y - TextRect().y + view.scroll) / line_height);
          clicked_line = Math::Clamp<I32>(clicked_line, 0, (I32)buffer.lines.size() - 1);


          // Fold chevron lives in its own column, left of the line number
          bool fold_handled = false;
          I32 fold_line = 0;
          if (HitTestFoldColumn(resources, event.button.x, event.button.y, &fold_line)) {
            for (const auto &fr : fold_ranges) {
              if (fr.start_line == fold_line) {
                if (folded_lines.count(fold_line)) {
                  folded_lines.erase(fold_line);
                } else {
                  folded_lines.insert(fold_line);
                  if (cursor_a.line > fr.start_line && cursor_a.line <= fr.end_line) {
                    cursor_a = { fr.start_line, 0 };
                    cursor_b = cursor_a;
                  }
                }
                fold_handled = true;
                return true;
              }
            }
          }

          // A click on the quick-fix bulb (breakpoint column of the current
          // line) opens the code-action menu instead of toggling a breakpoint.
          if (!fold_handled && HitTestLightbulb(resources, event.button.x, event.button.y)) {
            OpenCodeActionsFromPreview();
            return true;
          }

          // A click on the change strip (just left of the text, on a changed
          // line) reverts that hunk instead of toggling a breakpoint.
          I32 strip_line = 0;
          if (!fold_handled && HitTestGitStrip(resources, event.button.x, event.button.y, &strip_line)) {
            cursor_a = cursor_b = {strip_line, 0};
            RevertGitHunkAtCursor();
            return true;  // the strip is the revert zone; don't also toggle a breakpoint
          }

          if (!fold_handled) {
            // Toggle breakpoint on this line (1-indexed)
            int target_line = clicked_line + 1;
            auto it = std::find(breakpoints.begin(), breakpoints.end(), target_line);
            if (it != breakpoints.end()) {
              breakpoints.erase(it);
            } else {
              breakpoints.push_back(target_line);
              std::sort(breakpoints.begin(), breakpoints.end());
            }
            if (on_breakpoints_changed) {
              on_breakpoints_changed(file_target.filename, breakpoints);
            }
            return true;
          }
        }
      }

      auto result = vi.Map(resources, {event.button.x, event.button.y});

      if (event.button.clicks >= 3) {
        // Triple-click: Select line
        cursor_b = BufferCurs{ result.cursor.line, 0 };
        if (result.cursor.line + 1 < (IZ)buffer.lines.size()) {
          cursor_a = BufferCurs{ result.cursor.line + 1, 0 };
        } else {
          cursor_a = BufferCurs{ result.cursor.line, (int)buffer.LineLength(result.cursor.line) };
        }
      } else if (event.button.clicks == 2) {
        // Double-click: Select word
        _EdSelectWordAt(buffer, result.cursor, cursor_b, cursor_a);
      } else if ((SDL_GetModState() & SDL_KMOD_ALT) && (SDL_GetModState() & SDL_KMOD_SHIFT)) {
        if (!extra_cursors.empty()) CollapseToSingleCursor();
        cursor_a = result.cursor;
        cursor_b = cursor_a;
        box_anchor = result.cursor;
      } else if (SDL_GetModState() & SDL_KMOD_ALT) {
        // Alt+Click: add extra cursor at click position
        extra_cursors.push_back({result.cursor, result.cursor});
        MergeCursors();
      } else if (SDL_GetModState() & SDL_KMOD_SHIFT) {
        // Shift+Click: Extend selection from current anchor (cursor_b)
        cursor_a = result.cursor;
      } else {
        // Single-click: Reset selection anchor to click position
        if (!extra_cursors.empty()) CollapseToSingleCursor();
        cursor_a = result.cursor;
        cursor_b = cursor_a;
      }

      enable_completions = false;
      show_hover = false;
      _EdFocusCursor(*this);
      return true;
    }
  }

  return false;
}

void Editor::ScrollByPixels(F32 dy, ResourcePack &resources)
{
  auto vi = _EdGetViewInfo(*this);
  target_scroll = Math::Clamp(target_scroll + dy, 0.0f, vi.MaxScrollY(resources));
}

bool Editor::IsFile(std::string_view path) const
{
  return this->file_target.is_file && FS::SamePath(this->file_target.filename, path);
}

LspClient *Editor::GetLSP()
{
  if (this->file_target.is_file && !this->IsHex() && !this->is_large_file) {
    return this->lsp_service.GetClient(this->file_target.filename);
  }

  return nullptr;
}

auto Editor::MoveVertically(BufferCurs cursor, I32 lines) const -> BufferCurs
{
  cursor = buffer.SanitizeCursor(cursor);
  BufferCurs moved = buffer.MoveCursor(cursor, 0, lines);
  if (moved.line == cursor.line) return moved;
  I32 vcol = TabsVisualColumn(buffer.lines[cursor.line].data, cursor.column, res->tab_width);
  moved.column = TabsColumnAtVisual(buffer.lines[moved.line].data, vcol, res->tab_width);
  return moved;
}

void Editor::MoveCursor(I32 by_x, I32 by_y)
{
  show_hover = false;
  auto move = [&](BufferCurs c) {
    return by_x == 0 && by_y != 0 ? MoveVertically(c, by_y) : buffer.MoveCursor(c, by_x, by_y);
  };
  if (!extra_cursors.empty()) {
    auto all = GetAllCursors();
    for (auto &cp : all) {
      cp.active = move(cp.active);
      if (!this->is_selecting) cp.anchor = cp.active;
    }
    cursor_a = all[0].active;
    cursor_b = all[0].anchor;
    extra_cursors.assign(all.begin() + 1, all.end());
    MergeCursors();
  } else {
    cursor_a = move(cursor_a);
    if (!this->is_selecting) {
      cursor_b = cursor_a;
    }
  }
  _EdFocusCursor(*this);
}

// After an edit that isn't typing (undo/redo, resolving a hunk): refresh
// everything derived from the text (folds, conflict hunks, markdown tables),
// and don't pop up completions for it.
static void _EdAfterNonTypingEdit(Editor &editor)
{
  _EdInvalidateSrc(editor);
  editor.enable_completions = false;
}

void Editor::Undo()
{
  if (this->IsHex()) return;  // read-only
  Doctor::LogInfo("Undo");
  _EdUndo(*this);
  _EdAfterNonTypingEdit(*this);
}

void Editor::Redo()
{
  if (this->IsHex()) return;
  Doctor::LogInfo("Redo");
  _EdRedo(*this);
  _EdAfterNonTypingEdit(*this);
}

void Editor::Copy()
{
  _EdStage(*this);
  _EdCopy(*this);
}

void Editor::Cut()
{
  _EdStage(*this);
  _EdCut(*this);
}

void Editor::Paste()
{
  _EdStage(*this);
  _EdPaste(*this);
}

void Editor::SelectAll()
{
  _EdStage(*this);
  _EdSelectAll(*this);
  _EdFocusCursor(*this);
}

void Editor::SelectLine()
{
  _EdStage(*this);
  extra_cursors.clear();
  int line = cursor_a.line;
  cursor_b = {line, 0};
  cursor_a = (line + 1 < (int)buffer.lines.size()) ? BufferCurs{line + 1, 0}
                                                   : BufferCurs{line, (int)buffer.LineLength(line)};
  _EdFocusCursor(*this);
}

auto Editor::CursorAt(ResourcePack &resources, F32 x, F32 y) -> BufferCurs
{
  return _EdGetViewInfo(*this).Map(resources, {x, y}).cursor;
}

auto GhostText::SplitWord() const -> std::pair<std::string, std::string>
{
  size_t i = 0;
  while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) {
    i++;
  }
  if (i < text.size() && (std::isalnum((unsigned char)text[i]) || text[i] == '_')) {
    while (i < text.size() && (std::isalnum((unsigned char)text[i]) || text[i] == '_')) {
      i++;
    }
  } else if (i < text.size()) {
    i++;
  }

  if (i == 0) i = 1;

  return {text.substr(0, i), text.substr(i)};
}

bool Editor::AcceptGhostText()
{
  if (ghost.Empty()) return false;
  std::string text_to_insert = std::move(ghost.text);
  ghost.Clear();
  Insert(text_to_insert);
  return true;
}

bool Editor::AcceptGhostTextWord()
{
  if (ghost.Empty()) return false;

  auto [word, remaining] = ghost.SplitWord();
  ghost.text.clear();

  Insert(word);

  if (!remaining.empty()) {
    ghost.text = remaining;
    ghost.cursor = cursor_a;
  }
  return true;
}

void Editor::Insert(std::string_view text)
{
  show_hover = false;
  ghost.Clear();
  last_edit_time = SDL_GetTicks();
  ghost.Ask();

  if (!extra_cursors.empty()) {
    // Multi-cursor insert: apply in reverse document order via _EdDo for undo support
    auto all = GetAllCursors();
    _EdStage(*this);
    std::vector<CursorPair> updated(all.size());

    for (int i = (int)all.size() - 1; i >= 0; i--) {
      auto &cp = all[i];
      BufferCurs old_to = std::max(cp.active, cp.anchor);
      if (!buffer.CursorsEqual(cp.active, cp.anchor)) {
        BufferRange sel = {cp.active, cp.anchor};
        if (sel.from > sel.to) std::swap(sel.from, sel.to);
        cursor_a = sel.to; cursor_b = sel.from;
        _EdDo(*this, TxtAction{.type = TxtAction::Type::REMOVE, .range = sel, .txt = buffer.GetRange(sel)});
      } else {
        cursor_a = cp.active; cursor_b = cp.active;
      }
      _EdDo(*this, TxtAction{.type = TxtAction::Type::INSERT, .range = {cursor_a, cursor_a}, .txt = std::string(text)});
      updated[i] = {cursor_a, cursor_a};
      _EdShiftCursorsPast(updated, i + 1, old_to, cursor_a);
    }

    cursor_a = updated[0].active; cursor_b = updated[0].anchor;
    extra_cursors.assign(updated.begin() + 1, updated.end());

    _EdInvalidateSrc(*this);
    _EdFocusCursor(*this);
  } else {
    if (!buffer.CursorsEqual(cursor_a, cursor_b)) {
      BufferRange sel = {cursor_a, cursor_b};
      if (sel.from > sel.to) std::swap(sel.from, sel.to);
      _EdDo(*this, TxtAction{
        .type = TxtAction::Type::REMOVE,
        .range = sel,
        .txt = buffer.GetRange(sel)
      });
    }

    _EdDo(*this, TxtAction{
      .type = TxtAction::Type::INSERT,
      .range = { cursor_a, cursor_a },
      .txt = std::string(text)
    });
  }

  if (text == "(" || text == ",") {
    this->RequestSignatureHelp(text);
  } else if (text == ")") {
    this->show_signature_help = false;
  }
}

void Editor::Remove()
{
  show_hover = false;
  ghost.Clear();
  last_edit_time = SDL_GetTicks();
  ghost.Ask();

  if (!extra_cursors.empty()) {
    // Multi-cursor remove: apply in reverse document order via _EdDo for undo support
    auto all = GetAllCursors();
    _EdStage(*this);
    std::vector<CursorPair> updated(all.size());

    for (int i = (int)all.size() - 1; i >= 0; i--) {
      auto &cp = all[i];
      BufferRange range;
      if (buffer.CursorsEqual(cp.active, cp.anchor)) {
        range = buffer.CursorRemoveRange(cp.active);
      } else {
        range = {cp.active, cp.anchor};
        if (range.from > range.to) std::swap(range.from, range.to);
      }
      cursor_a = range.to; cursor_b = range.from;
      _EdDo(*this, TxtAction{.type = TxtAction::Type::REMOVE, .range = range, .txt = buffer.GetRange(range)});
      updated[i] = {cursor_a, cursor_a};
      _EdShiftCursorsPast(updated, i + 1, range.to, cursor_a);
    }

    cursor_a = updated[0].active; cursor_b = updated[0].anchor;
    extra_cursors.assign(updated.begin() + 1, updated.end());

    _EdInvalidateSrc(*this);
    _EdFocusCursor(*this);
  } else {
    TxtAction edit = {};
    edit.type = TxtAction::Type::REMOVE;
    if (buffer.CursorsEqual(cursor_a, cursor_b))
      edit.range = buffer.CursorRemoveRange(cursor_a);
    else {
      edit.range = {cursor_a, cursor_b};
      if (edit.range.from > edit.range.to) std::swap(edit.range.from, edit.range.to);
    }
    edit.txt = buffer.GetRange(edit.range);
    _EdDo(*this, edit);
  }
}

void Editor::SetRect(Rect new_rect)
{
  if (this->merge_view) {
    this->merge_view->Layout(*this, new_rect); // sets rect to the middle pane
  } else {
    this->rect = new_rect;
  }
  if (this->center_on_layout && this->rect.w > 0 && this->rect.h > 0) {
    this->center_on_layout = false;
    this->CenterScrollToCursor();
  }
}

bool Editor::HitTestGitStrip(ResourcePack &resources, F32 x, F32 y, I32 *out_line) const
{
  if (!this->has_git_baseline || this->gutter_diffs.empty() || buffer.lines.empty()) return false;

  // The strip sits in the padding gap between the line number and the text; use
  // the same metrics as the gutter draw (with the no-font 8px/byte fallback, so
  // this works headless too).
  char last_number[32] = {0};
  snprintf(last_number, 32, "%03d\n", (int)buffer.lines.size());
  F32 number_w = GetTextSize(resources, "font.code", last_number).x;
  F32 base = rect.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W + number_w;
  F32 band_left = base + LINE_NUMBER_PADDING * 2 - 4;   // a hair left of the 3px bar
  F32 band_right = base + LINE_NUMBER_PADDING * 3;       // the gutter's right edge
  if (x < band_left || x >= band_right) return false;

  TTF_Font *font = resources.GetFont("font.code");
  F32 line_height = (font ? TTF_GetFontSize(font) : 16.0f) * 1.5f;
  if (line_height <= 0.0f) return false;

  I32 line = (I32)std::floor((y - TextRect().y + view.scroll) / line_height);
  if (line < 0 || line >= (I32)buffer.lines.size() || line >= (I32)gutter_diffs.size()) return false;
  if (gutter_diffs[line] == GutterDiffKind::NONE) return false;

  if (out_line) *out_line = line;
  return true;
}

bool Editor::HitTestFoldColumn(ResourcePack &resources, F32 x, F32 y, I32 *out_line) const
{
  if (x < rect.x + BREAKPOINT_COLUMN_W || x >= rect.x + BREAKPOINT_COLUMN_W + FOLD_COLUMN_W) return false;
  if (buffer.lines.empty()) return false;

  TTF_Font *font = resources.GetFont("font.code");
  if (!font) return false;
  F32 line_height = TTF_GetFontSize(font) * 1.5f;
  if (line_height <= 0.0f) return false;

  I32 line = (I32)std::floor((y - TextRect().y + view.scroll) / line_height);
  line = Math::Clamp<I32>(line, 0, (I32)buffer.lines.size() - 1);

  if (out_line) *out_line = line;
  return true;
}

void Editor::RefreshGitBaseline()
{
  this->has_git_baseline = false;
  this->git_baseline_text.Release();
  this->git_repo_root.clear();
  this->gutter_diff_dirty = true;

  if (!this->file_target.is_file || this->file_target.filename.empty() || this->is_diff || this->IsHex() ||
      this->is_large_file) {
    return;
  }

  std::filesystem::path file_p(this->file_target.filename);
  std::string parent_dir = file_p.parent_path().string();
  if (parent_dir.empty()) parent_dir = ".";

  auto repo_opt = GitService::DetectRepo(parent_dir);
  if (repo_opt.has_value()) {
    this->git_repo_root = *repo_opt;
    std::error_code ec;
    std::string rel_p = std::filesystem::relative(file_p, this->git_repo_root, ec).string();
    if (!ec && !rel_p.empty()) {
      std::string head_content = GitService::GetFileAtHead(this->git_repo_root, rel_p);
      if (!head_content.empty()) {
        this->git_baseline_text = RefCnt<const std::string>::Make(std::move(head_content));
        this->has_git_baseline = true;
        return;
      }
    }
  }

  // Non-git or untracked: fallback to disk content if available
  auto disk_str = FS::ReadRawFileString(this->file_target.filename);
  if (disk_str.has_value()) {
    this->git_baseline_text = RefCnt<const std::string>::Make(std::move(*disk_str));
    this->has_git_baseline = true;
  }
}

void Editor::UpdateGutterDiff()
{
  // A large file's diff would copy and compare all of it every two seconds.
  if (this->is_diff || this->IsSpecialTab() || this->IsHex() || this->is_large_file) {
    this->gutter_diffs.clear();
    return;
  }

  Uint64 now = SDL_GetTicks();
  if (!this->gutter_diff_dirty && (now - this->last_gutter_diff_update_time < 2000)) {
    return;
  }

  // Debounce rapid typing (200ms)
  if (this->gutter_diff_dirty && (now - this->last_edit_time < 200) && this->last_gutter_diff_update_time != 0) {
    return;
  }

  this->gutter_diff_dirty = false;
  this->last_gutter_diff_update_time = now;

  if (!this->has_git_baseline) {
    this->RefreshGitBaseline();
  }

  if (this->has_git_baseline) {
    std::string current_text = this->buffer.GetRange(this->buffer.GetWholeRange());
    std::string_view baseline_text = this->git_baseline_text ? std::string_view(*this->git_baseline_text) : std::string_view();
    this->gutter_diffs = ComputeGutterDiff(baseline_text, current_text, this->buffer.lines.size());
  } else {
    this->gutter_diffs.assign(this->buffer.lines.size(), GutterDiffKind::NONE);
  }
}

// Makes the buffer the file's text `raw` (stamped `stamp`) as one undoable
// edit of just the lines that differ, so the cursors and the scroll keep
// their place. False (nothing changed) if it isn't text.
static
bool _EdTakeDiskText(Editor &editor, std::optional<FS::FileStamp> stamp, std::string_view raw)
{
  DocInfo info = DocDetect(raw);
  if (info.type == DocType::BINARY) {
    return false;
  }
  _EdNormalizeDocInfo(info);
  editor.doc_info = info;
  std::string text = DocConvToStr(raw, DocConvDir::READ, info);

  std::vector<std::string_view> lines;
  for (size_t start = 0;;) {
    size_t nl = text.find('\n', start);
    lines.push_back(std::string_view(text).substr(start, nl == std::string::npos ? std::string::npos : nl - start));
    if (nl == std::string::npos) break;
    start = nl + 1;
  }
  Buffer &buf = editor.buffer;
  I32 old_n = (I32)buf.lines.size();
  I32 new_n = (I32)lines.size();
  I32 prefix = 0;
  while (prefix < old_n && prefix < new_n && buf.lines[prefix].data == lines[prefix]) prefix++;
  I32 suffix = 0;
  while (suffix < old_n - prefix && suffix < new_n - prefix &&
         buf.lines[old_n - 1 - suffix].data == lines[new_n - 1 - suffix]) {
    suffix++;
  }

  if (prefix < old_n || prefix < new_n) {
    // Lines [prefix, old_n - suffix) become [prefix, new_n - suffix). With
    // no common last lines, the edit runs to the end, which has no '\n'
    // after it: it then starts at the end of the line before instead.
    BufferRange range;
    std::string insert;
    if (suffix > 0) {
      range = {{prefix, 0}, {old_n - suffix, 0}};
      for (I32 i = prefix; i < new_n - suffix; i++) {
        insert.append(lines[i]);
        insert.push_back('\n');
      }
    } else if (prefix == 0) {
      range = buf.GetWholeRange();
      insert = text;
    } else {
      range = {{prefix - 1, buf.LineLength(prefix - 1)}, buf.GetEndCursor()};
      for (I32 i = prefix; i < new_n; i++) {
        insert.push_back('\n');
        insert.append(lines[i]);
      }
    }

    I32 shift = new_n - old_n;
    auto keep_place = [&](BufferCurs c) -> BufferCurs {
      if (c.line >= old_n - suffix && suffix > 0) c.line += shift;
      return c;
    };
    BufferCurs cursor_a = keep_place(editor.cursor_a);
    BufferCurs cursor_b = keep_place(editor.cursor_b);
    std::vector<CursorPair> extra = editor.extra_cursors;
    for (CursorPair &pair : extra) pair = {keep_place(pair.active), keep_place(pair.anchor)};
    F32 scroll = editor.target_scroll;
    F32 scroll_x = editor.target_scroll_x;

    _EdStage(editor);
    if (!Buffer::RangeEmpty(range)) {
      _EdDo(editor, TxtAction{.type = TxtAction::Type::REMOVE, .range = range, .txt = buf.GetRange(range)});
    }
    if (!insert.empty()) {
      _EdDo(editor, TxtAction{.type = TxtAction::Type::INSERT, .range = {range.from, range.from}, .txt = insert});
    }
    _EdAfterNonTypingEdit(editor);

    editor.cursor_a = buf.SanitizeCursor(cursor_a);
    editor.cursor_b = buf.SanitizeCursor(cursor_b);
    for (CursorPair &pair : extra) pair = {buf.SanitizeCursor(pair.active), buf.SanitizeCursor(pair.anchor)};
    editor.extra_cursors = std::move(extra);
    editor.target_scroll = scroll;
    editor.target_scroll_x = scroll_x;
  }

  // It matches the disk now.
  editor.is_dirty = false;
  editor.enable_completions = false;
  DiskRecordBytes(editor.disk, stamp, raw);
  editor.disk_notice = Editor::DiskNotice::NONE;
  editor.RefreshGitBaseline();
  editor.UpdateGutterDiff();
  return true;
}

bool Editor::ReloadFromFile()
{
  if (!this->file_target.is_file || this->file_target.filename.empty() || this->is_diff) {
    return false;
  }
  std::optional<FS::FileStamp> stamp = DiskStampOf(this->file_target.filename);
  auto raw = FS::ReadRawFileString(this->file_target.filename);
  if (!raw.has_value()) {
    return false;
  }
  return _EdTakeDiskText(*this, stamp, *raw);
}

auto Editor::CheckDisk() -> DiskAction
{
  if (!this->TracksDisk()) return DiskAction::NONE;
  DiskNow now;
  std::optional<std::string> bytes;
  DiskAction action = DiskProbe(*this, this->disk, this->is_dirty, now, bytes);
  switch (action) {
  case DiskAction::NONE:
  case DiskAction::READ:
    break;
  case DiskAction::RECORD:
    // Back to what the buffer matched (or was told to keep): nothing to settle.
    DiskRecordBytes(this->disk, now.stamp, *bytes);
    this->disk_notice = DiskNotice::NONE;
    break;
  case DiskAction::RELOAD:
    // Not text anymore: flagged, and left for the user.
    if (!_EdTakeDiskText(*this, now.stamp, *bytes)) {
      DiskMarkSeen(this->disk, now.stamp, *bytes);
      this->disk_notice = DiskNotice::CHANGED;
    }
    break;
  case DiskAction::ADOPT:
    DiskRecordBytes(this->disk, now.stamp, *bytes);
    this->is_dirty = false;
    this->disk_notice = DiskNotice::NONE;
    break;
  case DiskAction::CONFLICT:
  case DiskAction::SEEN:
    DiskMarkSeen(this->disk, now.stamp, *bytes);
    this->disk_notice = DiskNotice::CHANGED;
    break;
  case DiskAction::DELETED:
    this->disk_notice = DiskNotice::DELETED;
    break;
  }
  return action;
}

bool Editor::ReplaceFileText(const std::string &text)
{
  if (!this->is_dirty) {
    BufferCurs end = this->buffer.GetEndCursor();
    this->ApplyTextEdits({LspTextEdit{0, 0, end.line, end.column, text}});
    return this->Save(SaveBy::TOOL);
  }
  if (!FS::WriteRawFile(this->file_target.filename, {(U8*)text.data(), text.size()})) return false;
  this->CheckDisk();
  return true;
}

void Editor::Draw(GfxBuilder &gfx, ResourcePack &resources)
{
  if (this->merge_view) {
    this->merge_view->Draw(*this, gfx, resources);
  } else {
    this->DrawContent(gfx, resources);
  }
}

void Editor::DrawContent(GfxBuilder &gfx, ResourcePack &resources)
{
  // Bars that aren't drawn mustn't keep their place for the mouse.
  bool replaces_text = (bool)this->content_view;
  if (replaces_text || !this->show_vscrollbar) this->vscrollbar.Hide();
  if (replaces_text || !this->show_hscrollbar) this->hscrollbar.Hide();
  if (this->content_view) {
    this->content_view->Draw(*this, this->rect, gfx, resources);
  } else {
    this->UpdateGutterDiff();
    this->UpdateSymbolHighlights(SDL_GetTicks());
    this->UpdateSemanticTokens(SDL_GetTicks());
    I32 top = std::max<I32>(0, (I32)(view.scroll / 16.0f));
    I32 bot = top + (I32)(rect.h / 16.0f) + 10;
    this->UpdateInlayHints(SDL_GetTicks(), top, bot);
    if (ReduceMotion()) {
      // E-ink / reduce-motion: snap, so scrolling is one clean redraw, not an
      // eased sequence of partial refreshes.
      view.scroll = target_scroll;
      view.scroll_x = target_scroll_x;
    } else {
      view.scroll += (target_scroll - view.scroll) / 2.0f;
      view.scroll_x += (target_scroll_x - view.scroll_x) / 2.0f;
    }
    auto vi = _EdGetViewInfo(*this);
    this->UpdateSpellcheck(vi, resources);
    vi.Draw(gfx, resources);
    this->cursor_rect = vi.CursorRect(resources, this->cursor_a);
  }
  this->DrawScopeBars(gfx, resources);
}

void Editor::ShowAsTable(ResourcePack &resources)
{
  this->can_show_table = true;
  if (!this->IsTableShown()) this->ToggleTableView(resources);
}

void Editor::ToggleTableView(ResourcePack &resources)
{
  if (!this->can_show_table) {
    return;
  }

  if (TableView *table = this->Table()) {
    // Back in the text where the table's active cell is, with any edit kept.
    table->CommitEdit(*this);
    BufferCurs at = table->ActiveCellCursor(*this);
    this->content_view = Box<ContentView>();
    this->cursor_a = this->cursor_b = at;
    this->CenterScrollToCursor();
  } else if (!this->content_view) {  // an image or hex tab has no text to tabulate
    auto fresh = Box<TableView>::Make();
    fresh->Open(*this, resources);
    this->content_view = std::move(fresh);
  }
}

bool Editor::ReopenAsHex()
{
  if (this->IsHex() || this->is_dirty || !this->file_target.is_file || this->file_target.filename.empty() ||
      this->is_diff || this->review || this->merge_view || this->IsSpecialTab()) {
    return false;
  }
  if (!this->IsImage()) {
    if (LspClient *lsp_client = this->GetLSP()) lsp_client->SendCloseFile({.path = this->file_target.filename});
  }
  this->content_view = Box<ContentView>();
  this->buffer = Buffer();
  this->action_log.Clear();
  this->cursor_a = this->cursor_b = {};
  this->extra_cursors.clear();
  this->fold_ranges.clear();
  this->folded_lines.clear();
  _EdShowHex(*this);
  return true;
}

bool Editor::ReopenAsText()
{
  if (!this->IsHex() || !this->Hex()->head_is_text) return false;
  const std::string &filename = this->file_target.filename;
  std::optional<FS::FileStamp> stamp = DiskStampOf(filename);
  std::optional<std::string> file = FS::ReadRawFileString(filename);
  if (!file) return false;
  DocInfo info = DocDetect(*file);
  if (info.type == DocType::BINARY) return false;  // past the head

  this->content_view = Box<ContentView>();
  DiskRecordBytes(this->disk, stamp, *file);
  _EdNormalizeDocInfo(info);
  this->doc_info = info;
  if (doc_info_override) doc_info_override(filename, this->doc_info);
  std::string ext = std::filesystem::path(filename).extension().string();
  this->can_show_table = ext == ".csv" || ext == ".tsv";
  this->is_markdown = ext == ".md" || ext == ".markdown";
  std::string text = DocConvToStr(*file, DocConvDir::READ, info);
  this->buffer.Insert({}, text);
  this->action_log.Clear();
  this->cursor_a = this->cursor_b = {};
  if (LspClient *lsp_client = this->GetLSP()) {
    lsp_client->SendOpenFile({.path = filename, .file = text});
  }
  _EdInvalidateSrc(*this);
  this->is_dirty = false;
  this->enable_completions = false;
  this->RefreshGitBaseline();
  this->UpdateGutterDiff();
  return true;
}

auto Editor::GetCursorRect(ResourcePack &/*res*/) -> Rect
{
  return this->cursor_rect;
}

auto Editor::GetCompletions() -> std::vector<std::string>
{
  if (this->IsTableShown()) {
    return {};
  }

  if (!this->enable_completions) {
    return {};
  }

  std::vector<std::string> result;

  if (LspClient *lsp_client = GetLSP(); lsp_client) {
    auto now = std::chrono::system_clock::now();

    // Re-asked every half second, but not over one still being answered:
    // that would cancel it, and a slow server would never get to answer.
    if ((now-this->completions_debounce) >= 0.5s && !lsp_client->Pending(this, "textDocument/completion")) {
      this->completions_debounce = now;
      _EdRequestCompletions(*this, *lsp_client);
    }

    int i = 0;
    for (const auto &completion : this->lsp_completions) {
      if (i >= 10) {
        break;
      }
      result.push_back(completion.label);
      i++;
    }
  }

  if (this->extension && this->ext_state) {
    auto doc = _EdMakeDocInfo(*this);
    auto ext_completions = this->extension->GetCompletions(*this->ext_state, doc);
    std::string typed_word;
    int w_start = _EdWordStart(*this);
    if (cursor_a.column > w_start && cursor_a.line < (int)buffer.lines.size()) {
      typed_word = buffer.GetRange({{cursor_a.line, w_start}, cursor_a});
    }

    for (const auto &c : ext_completions) {
      if (result.size() >= 15) break;
      if (!typed_word.empty()) {
        if (c.size() < typed_word.size()) continue;
        bool match = true;
        for (size_t k = 0; k < typed_word.size(); k++) {
          if (std::tolower((unsigned char)c[k]) != std::tolower((unsigned char)typed_word[k])) {
            match = false;
            break;
          }
        }
        if (!match) continue;
      }
      if (std::find(result.begin(), result.end(), c) == result.end()) {
        result.push_back(c);
      }
    }
  }

  return result;
}

void Editor::Focus()
{
  this->is_focus_request = true;
}

void Editor::Rehighlight()
{
  if (this->extension && this->ext_state) {
    auto doc = _EdMakeDocInfo(*this);
    this->extension->OnBufferOpen(*this->ext_state, doc);
  }
}

void Editor::AckFocus()
{
  if (this->is_focus_request) {
    this->is_focused = true;
    this->is_focus_request = false;
  }
}

void Editor::CenterScrollToCursor()
{
  // Not laid out yet (a tab opened this frame): centering against a 0x0 view
  // would scroll sideways by the gutter width. Do it once there is a rect.
  if (this->rect.w <= 0 || this->rect.h <= 0) {
    this->center_on_layout = true;
    return;
  }
  auto text_view = _EdGetViewInfo(*this);
  auto caret_rect = text_view.CursorRect(*this->res, this->cursor_a);
  // Calculate exact absolute Y position of cursor and center it
  F32 absolute_y = caret_rect.y - text_view.view_box.y + text_view.scroll;
  this->target_scroll = absolute_y - (text_view.view_box.h / 2.0f);
  if (this->target_scroll < 0) this->target_scroll = 0;

  if (!this->word_wrap) {
    F32 absolute_x = caret_rect.x - text_view.view_box.x + text_view.scroll_x;
    this->target_scroll_x = absolute_x - (text_view.view_box.w / 2.0f);
    if (this->target_scroll_x < 0) this->target_scroll_x = 0;
  }
}

void Editor::MoveLineUp() {
  if (this->is_diff) return;
  if (cursor_a.line <= 0) return;

  I32 cur_line = cursor_a.line;
  I32 cur_col = cursor_a.column;

  _EdSwapLines(*this, cur_line - 1, cur_line);

  // Update cursor
  I32 newLineLen = buffer.LineLength(cur_line - 1);
  cursor_a.line = cur_line - 1;
  cursor_a.column = cur_col > newLineLen ? newLineLen : cur_col;
  cursor_b = cursor_a;
}

void Editor::MoveLineDown() {
  if (this->is_diff) return;
  if (cursor_a.line + 1 >= (I32)buffer.lines.size()) return;

  I32 cur_line = cursor_a.line;
  I32 cur_col = cursor_a.column;

  _EdSwapLines(*this, cur_line, cur_line + 1);

  // Update cursor
  I32 new_line_len = buffer.LineLength(cur_line + 1);
  cursor_a.line = cur_line + 1;
  cursor_a.column = cur_col > new_line_len ? new_line_len : cur_col;
  cursor_b = cursor_a;
}

void Editor::DuplicateLines(bool below)
{
  if (!this->IsEditable()) return;
  if (!extra_cursors.empty()) CollapseToSingleCursor();
  auto [first, last] = _EdSelectedLines(*this);
  std::vector<std::string> lines;
  for (I32 i = first; i <= last; i++) lines.push_back(buffer.lines[i].data);
  I32 count = last - first + 1;
  BufferCurs a = cursor_a, b = cursor_b;

  std::vector<std::string> doubled = lines;
  doubled.insert(doubled.end(), lines.begin(), lines.end());
  _EdReplaceSelectedLines(*this, first, last, doubled);

  // Below, the selection moves onto the copy; above, it stays where it was
  // (which is now the upper copy).
  I32 shift = below ? count : 0;
  cursor_a = {a.line + shift, a.column};
  cursor_b = {b.line + shift, b.column};
  _EdFocusCursor(*this);
}

void Editor::DeleteLines()
{
  if (!this->IsEditable()) return;
  if (!extra_cursors.empty()) CollapseToSingleCursor();
  auto [first, last] = _EdSelectedLines(*this);
  I32 column = cursor_a.column;
  I32 line = first;
  if (last + 1 >= (I32)buffer.lines.size() && first > 0) {
    // The last lines have no break after them: take the one before, from
    // its end (its own text, and bookmark, stay where they are).
    line = first - 1;
    _EdStage(*this);
    _EdDo(*this, TxtAction{
      .type = TxtAction::Type::REMOVE,
      .range = {{first - 1, buffer.LineLength(first - 1)}, {last, buffer.LineLength(last)}},
      .txt = buffer.GetRange({{first - 1, buffer.LineLength(first - 1)}, {last, buffer.LineLength(last)}})
    });
    _EdAfterNonTypingEdit(*this);
  } else {
    ReplaceLines(first, last + 1, "");
  }
  line = Math::Min(line, (I32)buffer.lines.size() - 1);
  cursor_a = cursor_b = {line, Math::Min(column, buffer.LineLength(line))};
  _EdFocusCursor(*this);
}

// Lines [first, last] made into one: line first + i of them starts at column
// starts[i] of it, minus the leads[i] blanks it lost.
struct _EdJoin
{
  I32 first, last;
  std::vector<I32> starts, leads;
};

void Editor::JoinLines()
{
  if (!this->IsEditable()) return;
  // Each cursor's lines (a range needs two), merged where they share one.
  std::vector<CursorPair> cursors = GetAllCursors();
  std::vector<std::pair<I32, I32>> ranges;
  I32 last_line = (I32)buffer.lines.size() - 1;
  for (CursorPair &cp : cursors) {
    I32 first = Math::Min(cp.active.line, cp.anchor.line);
    I32 last = Math::Min(Math::Max(Math::Max(cp.active.line, cp.anchor.line), first + 1), last_line);
    if (first >= last) continue;
    ranges.push_back({first, last});
    // A cursor goes to its join: where its line ends now.
    if (cp.active == cp.anchor) cp.active = cp.anchor = {first, buffer.LineLength(first)};
  }
  if (ranges.empty()) return;
  std::sort(ranges.begin(), ranges.end());
  std::vector<_EdJoin> joins;
  for (auto [first, last] : ranges) {
    if (!joins.empty() && first <= joins.back().last) {
      joins.back().last = Math::Max(joins.back().last, last);
    } else {
      joins.push_back({first, last, {0}, {0}});
    }
  }

  auto blank = [](char c) { return c == ' ' || c == '\t'; };
  _EdStage(*this);
  // Bottom up, so the joins above keep their places; each one top down.
  for (auto join = joins.rbegin(); join != joins.rend(); ++join) {
    for (I32 l = join->first + 1; l <= join->last; l++) {
      const std::string &line = buffer.lines[join->first].data;
      const std::string &next = buffer.lines[join->first + 1].data;
      I32 lead = 0;
      while (lead < (I32)next.size() && blank(next[lead])) lead++;
      bool space = !line.empty() && !blank(line.back()) && lead < (I32)next.size() && next[lead] != ')' && next[lead] != ']';
      BufferCurs at = {join->first, buffer.LineLength(join->first)};  // in characters; blanks are one byte
      join->starts.push_back(at.column + (space ? 1 : 0));
      join->leads.push_back(lead);
      BufferRange range = {at, {join->first + 1, lead}};
      _EdDo(*this, TxtAction{.type = TxtAction::Type::REMOVE, .range = range, .txt = buffer.GetRange(range)});
      if (space) _EdDo(*this, TxtAction{.type = TxtAction::Type::INSERT, .range = {at, at}, .txt = " "});
    }
  }
  _EdStage(*this);

  // Every cursor end goes with its text, up by the lines joined above it.
  auto map = [&joins](BufferCurs at) {
    I32 removed = 0;
    for (const _EdJoin &join : joins) {
      if (at.line > join.last) {
        removed += join.last - join.first;
        continue;
      }
      I32 i = at.line - join.first;
      if (i > 0) at = {join.first, join.starts[i] + Math::Max(0, at.column - join.leads[i])};
      break;
    }
    return BufferCurs{at.line - removed, at.column};
  };
  for (CursorPair &cp : cursors) cp = {map(cp.active), map(cp.anchor)};
  cursor_a = cursors[0].active;
  cursor_b = cursors[0].anchor;
  extra_cursors.assign(cursors.begin() + 1, cursors.end());
  MergeCursors();
  _EdAfterNonTypingEdit(*this);
  _EdFocusCursor(*this);
}

void Editor::InsertLine(bool below)
{
  if (!this->IsEditable()) return;
  if (!extra_cursors.empty()) CollapseToSingleCursor();
  I32 line = cursor_a.line;
  const std::string &text = buffer.lines[line].data;
  std::string indent = text.substr(0, text.find_first_not_of(" \t") == std::string::npos ? text.size() : text.find_first_not_of(" \t"));
  _EdStage(*this);
  if (below) {
    cursor_a = cursor_b = {line, buffer.LineLength(line)};
    Insert("\n" + indent);
  } else {
    cursor_a = cursor_b = {line, 0};
    Insert(indent + "\n");
    cursor_a = cursor_b = {line, (I32)indent.size()};
  }
  _EdFocusCursor(*this);
}

void Editor::IndentLines()
{
  if (!this->IsEditable()) return;
  if (!extra_cursors.empty()) CollapseToSingleCursor();
  bool had_selection = !buffer.CursorsEqual(cursor_a, cursor_b);
  auto [first, last] = _EdSelectedLines(*this);
  std::string unit = _EdIndentUnit(*this);
  std::vector<std::string> lines;
  bool changed = false;
  for (I32 l = first; l <= last; l++) {
    const std::string &line = buffer.lines[l].data;
    changed |= !line.empty();
    lines.push_back(line.empty() ? line : unit + line);  // empty lines stay empty
  }
  if (!changed) return;

  BufferCurs cursor = cursor_a;
  bool cursor_line_has_text = !buffer.lines[cursor.line].data.empty();
  _EdReplaceSelectedLines(*this, first, last, lines);  // selects the lines whole
  if (!had_selection) {
    if (cursor_line_has_text) cursor.column += (I32)unit.size();
    cursor_a = cursor_b = cursor;
  }
}

void Editor::OutdentLines()
{
  if (!this->IsEditable()) return;
  if (!extra_cursors.empty()) CollapseToSingleCursor();
  _EdUntab(*this);
}

bool Editor::GoToMatchingBracket()
{
  auto [at, match] = _EdFindMatchingBracket(buffer, cursor_a);
  if (!at || !match) return false;
  char found = buffer.lines[match->line].data[match->column];
  bool closing = found == ')' || found == ']' || found == '}';
  if (!extra_cursors.empty()) CollapseToSingleCursor();
  cursor_a = cursor_b = {match->line, match->column + (closing ? 1 : 0)};
  _EdFocusCursor(*this);
  return true;
}

// Moves the cursor (and the selection's other end) off the lines a fold hides.
static void _EdKeepCursorOutOfFolds(Editor &editor)
{
  for (BufferCurs *cursor : {&editor.cursor_a, &editor.cursor_b}) {
    const FoldRange *outermost = nullptr;
    for (const FoldRange &range : editor.fold_ranges) {
      bool hides = editor.folded_lines.count(range.start_line) && cursor->line > range.start_line && cursor->line <= range.end_line;
      if (hides && (!outermost || range.start_line < outermost->start_line)) outermost = &range;
    }
    if (outermost) {
      *cursor = {outermost->start_line, std::min(cursor->column, editor.buffer.LineLength(outermost->start_line))};
    }
  }
}

void Editor::FoldAtCursor()
{
  const FoldRange *best = nullptr;
  for (const FoldRange &range : fold_ranges) {
    if (range.Size() <= 0 || !range.Contains(cursor_a.line) || folded_lines.count(range.start_line)) continue;
    if (!best || range.start_line > best->start_line) best = &range;  // the innermost starts last
  }
  if (!best) return;
  folded_lines.insert(best->start_line);
  _EdKeepCursorOutOfFolds(*this);
  _EdFocusCursor(*this);
}

void Editor::UnfoldAtCursor()
{
  const FoldRange *best = nullptr;
  for (const FoldRange &range : fold_ranges) {
    if (!range.Contains(cursor_a.line) || !folded_lines.count(range.start_line)) continue;
    if (!best || range.start_line > best->start_line) best = &range;
  }
  if (best) folded_lines.erase(best->start_line);
}

void Editor::FoldAll()
{
  for (const FoldRange &range : fold_ranges) {
    if (range.Size() > 0) folded_lines.insert(range.start_line);
  }
  _EdKeepCursorOutOfFolds(*this);
  _EdFocusCursor(*this);
}

void Editor::UnfoldAll()
{
  folded_lines.clear();
}

void Editor::ToggleBookmark(I32 line)
{
  if (line < 0 || line >= (I32)buffer.lines.size()) return;
  if (!bookmarks.erase(line)) bookmarks.insert(line);
}

void Editor::ClearBookmarks()
{
  bookmarks.clear();
}

bool Editor::JumpToBookmark(bool forward)
{
  if (bookmarks.empty()) return false;
  I32 line;
  if (forward) {
    auto it = bookmarks.upper_bound(cursor_a.line);
    line = it != bookmarks.end() ? *it : *bookmarks.begin();
  } else {
    auto it = bookmarks.lower_bound(cursor_a.line);
    line = it != bookmarks.begin() ? *std::prev(it) : *bookmarks.rbegin();
  }
  // Open every fold that hides the line.
  for (const FoldRange &range : fold_ranges) {
    if (line > range.start_line && line <= range.end_line) folded_lines.erase(range.start_line);
  }
  if (!extra_cursors.empty()) CollapseToSingleCursor();
  cursor_a = cursor_b = {line, 0};
  _EdFocusCursor(*this);
  return true;
}

void Editor::StartReview(std::string target_path, std::string tab_name, ExtensionAPI *ext,
                         std::string_view original, std::string_view proposed)
{
  this->doc_info = DocDetect(original.empty() ? proposed : original);
  _EdNormalizeDocInfo(this->doc_info);
  std::string orig = DocConvToStr(original, DocConvDir::READ, this->doc_info);
  std::string prop = DocConvToStr(proposed, DocConvDir::READ, this->doc_info);
  ReviewLayout layout = BuildReviewLayout(orig, prop);

  // filename is the real path so extensions highlight by its type, but not
  // is_file: nothing should save, LSP-sync or crash-snapshot the mixed text.
  this->file_target.is_file = false;
  this->file_target.filename = target_path;
  if (ext) {
    this->extension = ext;
    auto doc = _EdMakeDocInfo(*this);
    this->ext_state = ext->CreateState(doc);
  }

  this->buffer = Buffer();
  this->buffer.Insert({}, layout.text);
  this->action_log = TxtActionLog();
  this->review = ReviewSession{
    .target_path = std::move(target_path),
    .tab_name = std::move(tab_name),
    .hunks = std::move(layout.hunks),
    .on_finish = nullptr, // set by whoever opened the review
  };
  _EdInvalidateSrc(*this);
  this->is_dirty = false;
  this->enable_completions = false;

  BufferCurs first = {};
  if (!this->review->hunks.empty()) first = {this->review->hunks.front().Start(), 0};
  this->cursor_a = this->cursor_b = first;
  this->CenterScrollToCursor();
}

// Replaces hunk `index` with the sides in `keep`. Caller stages the batch and
// refreshes derived state.
static void _EdResolveHunk(Editor &editor, int index, HunkKeep keep)
{
  auto &hunks = editor.Hunks();
  ReviewHunk hunk = hunks[index];
  hunks.erase(hunks.begin() + index);

  HunkResolution r = ResolveReviewHunk(editor.buffer, hunk, keep);
  _EdDo(editor, TxtAction{
    .type = TxtAction::Type::REMOVE,
    .range = r.range,
    .txt = editor.buffer.GetRange(r.range)
  });
  if (!r.replacement.empty()) {
    _EdDo(editor, TxtAction{
      .type = TxtAction::Type::INSERT,
      .range = {r.range.from, r.range.from},
      .txt = r.replacement
    });
  }
  editor.cursor_a = editor.cursor_b = r.range.from;
}

bool Editor::ResolveHunkAt(int index, HunkChoice choice)
{
  if (is_diff || (review && review->finished)) return false;
  auto &hunks = Hunks();
  if (index < 0 || index >= (int)hunks.size()) return false;
  HunkKeep keep = hunks[index].KeepFor(choice);
  _EdStage(*this);
  _EdResolveHunk(*this, index, keep);
  _EdAfterNonTypingEdit(*this);
  _EdFocusCursor(*this);
  return true;
}

bool Editor::ResolveHunkAtCursor(HunkChoice choice)
{
  const auto &hunks = Hunks();
  for (int i = 0; i < (int)hunks.size(); i++) {
    if (hunks[i].Contains(cursor_a.line)) return ResolveHunkAt(i, choice);
  }
  return false;
}

bool Editor::JumpToHunk(bool forward)
{
  const auto &hunks = Hunks();
  if (hunks.empty()) return false;
  I32 cur = cursor_a.line;
  const ReviewHunk *target = nullptr;
  if (forward) {
    for (auto &h : hunks) {
      if (h.Start() > cur) { target = &h; break; }
    }
    if (!target) target = &hunks.front(); // wrap to the first one
  } else {
    for (auto it = hunks.rbegin(); it != hunks.rend(); ++it) {
      if (it->Start() < cur) { target = &(*it); break; }
    }
    if (!target) target = &hunks.back(); // wrap to the last one
  }
  cursor_a = cursor_b = {target->Start(), 0};
  _EdFocusCursor(*this);
  return true;
}

bool Editor::ResolveAllHunks(HunkChoice choice)
{
  if (!IsEditable() || (review && review->finished)) return false;
  auto &hunks = Hunks();
  if (hunks.empty()) return false;
  _EdStage(*this);
  // Last first, so resolving one never moves the ones still to go.
  while (!hunks.empty()) {
    int last = (int)hunks.size() - 1;
    _EdResolveHunk(*this, last, hunks[last].KeepFor(choice));
  }
  _EdAfterNonTypingEdit(*this);
  _EdFocusCursor(*this);
  return true;
}

// One uncommitted change against the git baseline, in buffer-line terms.
struct _GitHunk
{
  I32 b_start;      // first buffer line the change occupies (0-based)
  I32 b_count;      // how many buffer lines it occupies (0 for a pure deletion)
  std::string baseline;  // the baseline text for this span (empty for a pure addition)
};

// The uncommitted hunks vs the baseline, newline-exact, computed on demand.
// ctxlen 0 keeps each hunk a tight change block. Converts unified-diff's 1-based,
// count==0-quirked ranges into plain 0-based buffer spans.
static auto _EdGitHunks(const Editor &editor) -> std::vector<_GitHunk>
{
  std::vector<_GitHunk> out;
  if (!editor.has_git_baseline || !editor.git_baseline_text || !editor.IsEditable()) return out;

  std::string current = editor.buffer.GetRange(editor.buffer.GetWholeRange());
  std::string_view baseline = *editor.git_baseline_text;
  if (baseline == current) return out;

  DiffParsed diff = DiffCompute(baseline, current, "a", "b", 0);
  for (const DiffHunk &h : diff.diff) {
    IZ count_a = h.line_to_a - h.line_from_a;  // removed/baseline lines
    IZ count_b = h.line_to_b - h.line_from_b;  // added/current lines

    // Unified diff puts `from` one short when its count is 0 (the change sits
    // after that line); otherwise `from` is 1-based at the first line.
    I32 b_start = (I32)(count_b == 0 ? h.line_from_b : h.line_from_b - 1);
    if (b_start < 0) b_start = 0;

    // Rebuild the baseline span from the hunk's own removed lines (DiffParse
    // stripped each line's newline), so we don't re-slice the baseline text.
    std::string baseline_block;
    for (const DiffLine &dl : h.lines) {
      if (dl.kind == DiffLine::Kind::REMOVE) { baseline_block += dl.value; baseline_block += '\n'; }
    }

    out.push_back({ b_start, (I32)count_b, std::move(baseline_block) });
  }
  return out;
}

bool Editor::HasGitChanges() const
{
  for (GutterDiffKind k : this->gutter_diffs) {
    if (k != GutterDiffKind::NONE) return true;
  }
  return false;
}

bool Editor::RevertGitHunkAtCursor()
{
  if (!IsEditable()) return false;
  std::vector<_GitHunk> hunks = _EdGitHunks(*this);
  I32 line = cursor_a.line;
  for (const _GitHunk &h : hunks) {
    // An add/modify hunk occupies [b_start, b_start+b_count); a pure deletion
    // has no buffer lines, so match the line on either side of the gap.
    bool hit = h.b_count > 0
      ? (line >= h.b_start && line < h.b_start + h.b_count)
      : (line == h.b_start || line == h.b_start - 1);
    if (!hit) continue;
    // Replacing [b_start, b_start+b_count) with the baseline span restores the
    // modify/add cases; for a pure deletion b_count is 0, so it inserts.
    ReplaceLines(h.b_start, h.b_start + h.b_count, h.baseline);
    return true;
  }
  return false;
}

bool Editor::JumpToGitHunk(bool forward)
{
  std::vector<_GitHunk> hunks = _EdGitHunks(*this);
  if (hunks.empty()) return false;
  I32 cur = cursor_a.line;
  const _GitHunk *target = nullptr;
  if (forward) {
    for (const _GitHunk &h : hunks) { if (h.b_start > cur) { target = &h; break; } }
    if (!target) target = &hunks.front();  // wrap
  } else {
    for (auto it = hunks.rbegin(); it != hunks.rend(); ++it) {
      if (it->b_start < cur) { target = &(*it); break; }
    }
    if (!target) target = &hunks.back();  // wrap
  }
  I32 dest = target->b_start;
  if (dest > (I32)buffer.lines.size() - 1) dest = (I32)buffer.lines.size() - 1;
  if (dest < 0) dest = 0;
  cursor_a = cursor_b = {dest, 0};
  _EdFocusCursor(*this);
  return true;
}

void Editor::ReplaceLines(I32 from, I32 to, std::string_view text)
{
  if (!IsEditable()) return;
  BufferRange range = buffer.SanitizeRange({{from, 0}, {to, 0}});
  _EdStage(*this);
  if (range.from != range.to) {
    _EdDo(*this, TxtAction{
      .type = TxtAction::Type::REMOVE,
      .range = range,
      .txt = buffer.GetRange(range)
    });
  }
  if (!text.empty()) {
    _EdDo(*this, TxtAction{
      .type = TxtAction::Type::INSERT,
      .range = {range.from, range.from},
      .txt = std::string(text)
    });
  }
  cursor_a = cursor_b = range.from;
  _EdAfterNonTypingEdit(*this);
  _EdFocusCursor(*this);
}

void Editor::LoadReadOnly(ExtensionAPI *ext, std::string_view display_name, std::string_view text)
{
  this->file_target.is_file = false;
  this->file_target.filename = display_name;
  if (ext) {
    this->extension = ext;
    auto doc = _EdMakeDocInfo(*this);
    this->ext_state = ext->CreateState(doc);
  }
  this->buffer = Buffer();
  this->buffer.Insert({}, text);
  this->action_log = TxtActionLog();
  _EdInvalidateSrc(*this);
  this->read_only = true;
  this->is_dirty = false;
  this->enable_completions = false;
  this->cursor_a = this->cursor_b = {};
}

bool Editor::OpenMergeView(ExtensionRegistry &ext_registry)
{
  if (merge_view || !IsEditable() || Hunks().empty()) return false;
  Rect full = rect;
  merge_view = Box<MergeView>::Make(*this, ext_registry);
  if (!merge_view) return false;
  merge_view->Layout(*this, full);
  return true;
}

void Editor::CloseMergeView()
{
  if (!merge_view) return;
  rect = merge_view->full;
  merge_view = Box<MergeView>();
}

auto Editor::LineRect(ResourcePack &resources, I32 line) -> Rect
{
  auto vi = _EdGetViewInfo(*this);
  I32 last = std::max<I32>(0, (I32)buffer.lines.size() - 1);
  Rect r = vi.CursorRect(resources, {std::clamp<I32>(line, 0, last), 0});
  if (line > last) r.y += r.h * (F32)(line - last);
  return r;
}

bool Editor::FinishReview(bool save)
{
  if (!review || review->finished) return false;

  std::string written; // exactly what went to disk (line endings converted back)
  if (save) {
    _EdStage(*this);
    // Last first, so resolving one never moves the ones still to go.
    while (!review->hunks.empty()) {
      _EdResolveHunk(*this, (int)review->hunks.size() - 1, KeepSide(HunkSideKind::PROPOSED));
    }
    _EdAfterNonTypingEdit(*this);

    written = DocConvToStr(buffer.GetRange(buffer.GetWholeRange()), DocConvDir::WRITE, this->doc_info);
    if (review->write_file) {
      std::error_code ec;
      std::filesystem::path parent = std::filesystem::path(review->target_path).parent_path();
      if (!parent.empty()) std::filesystem::create_directories(parent, ec);
      if (!FS::WriteRawFile(review->target_path, {(U8*)written.data(), written.size()})) {
        Doctor::LogError("Review: failed to write %s", review->target_path.c_str());
        return false;
      }
    }
  }

  review->finished = true;
  is_dirty = false;
  if (review->on_finish) {
    review->on_finish(save ? ReviewOutcome::SAVED : ReviewOutcome::REJECTED, written);
  }
  return true;
}

void Editor::AcceptCompletion(int index)
{
  auto comp_list = GetCompletions();
  if (index < 0 || index >= (int)comp_list.size()) return;

  if (GetLSP() && index < (int)lsp_completions.size()) {
    const auto comp = lsp_completions[index]; // a copy: the edits below clear the list
    _EdStage(*this);

    if (comp.has_text_edit) {
      // Use the LSP-provided textEdit range and text
      BufferCurs from = {(int)comp.edit_start_line, (int)comp.edit_start_col};
      BufferCurs to   = {(int)comp.edit_end_line,   (int)comp.edit_end_col};
      if (!buffer.CursorsEqual(from, to)) {
        BufferRange r = {from, to};
        if (r.from > r.to) std::swap(r.from, r.to);
        _EdDo(*this, TxtAction{
          .type = TxtAction::Type::REMOVE,
          .range = r,
          .txt = buffer.GetRange(r)
        });
      }
      _EdDo(*this, TxtAction{
        .type = TxtAction::Type::INSERT,
        .range = {cursor_a, cursor_a},
        .txt = comp.edit_new_text
      });
    } else {
      // Fallback: replace the word at cursor with insertText or label
      std::string text = comp.insert_text.empty() ? comp.label : comp.insert_text;
      int word_start = _EdWordStart(*this);
      BufferCurs from = {cursor_a.line, word_start};
      if (!buffer.CursorsEqual(from, cursor_a)) {
        BufferRange r = {from, cursor_a};
        _EdDo(*this, TxtAction{
          .type = TxtAction::Type::REMOVE,
          .range = r,
          .txt = buffer.GetRange(r)
        });
      }
      _EdDo(*this, TxtAction{
        .type = TxtAction::Type::INSERT,
        .range = {cursor_a, cursor_a},
        .txt = text
      });
    }
  } else {
    // Non-LSP completion (Extension / SQL)
    std::string text = comp_list[index];
    _EdStage(*this);
    int word_start = _EdWordStart(*this);
    BufferCurs from = {cursor_a.line, word_start};
    if (!buffer.CursorsEqual(from, cursor_a)) {
      BufferRange r = {from, cursor_a};
      _EdDo(*this, TxtAction{
        .type = TxtAction::Type::REMOVE,
        .range = r,
        .txt = buffer.GetRange(r)
      });
    }
    _EdDo(*this, TxtAction{
      .type = TxtAction::Type::INSERT,
      .range = {cursor_a, cursor_a},
      .txt = text
    });
  }

  enable_completions = false;
  completion_selected = 0;
}

std::string Editor::GetWordAtCursor() const
{
  BufferCurs from, to;
  _EdSelectWordAt(buffer, cursor_a, from, to);
  return buffer.GetRange({from, to});
}

using _EdGotoRequest = UZ (LspClient::*)(const LspClientMsgReqDefinition &, const void *,
                                         LspOnResult<std::optional<LspDefinitionResult>>);

// Go to definition, declaration, ...: the answer is where the window goes.
static
auto _EdRequestGoto(Editor &editor, _EdGotoRequest send) -> void
{
  LspClient *lsp_client = editor.GetLSP();
  if (!lsp_client) return;
  lsp_client->CancelRequest(editor.lsp_goto_request);
  editor.lsp_goto = std::nullopt;
  editor.lsp_goto_request = (lsp_client->*send)({
    .text_document_uri = editor.file_target.filename,
    .cursor_line = editor.cursor_a.line,
    .cursor_column = editor.cursor_a.column
  }, &editor, [&editor](std::optional<LspDefinitionResult> target) {
    editor.lsp_goto_request = 0;
    editor.lsp_goto = std::move(target);
  });
}

void Editor::RequestDefinition()
{
  _EdRequestGoto(*this, &LspClient::SendReqDefinition);
}

void Editor::RequestDeclaration()
{
  _EdRequestGoto(*this, &LspClient::SendReqDeclaration);
}

void Editor::RequestImplementation()
{
  _EdRequestGoto(*this, &LspClient::SendReqImplementation);
}

void Editor::RequestTypeDefinition()
{
  _EdRequestGoto(*this, &LspClient::SendReqTypeDefinition);
}

void Editor::RequestHover()
{
  this->show_hover = true;
  if (LspClient *lsp_client = GetLSP(); lsp_client) {
    this->lsp_hover = std::nullopt;
    lsp_client->SendReqHover({
      .text_document_uri = file_target.filename,
      .cursor_line = cursor_a.line,
      .cursor_column = cursor_a.column
    }, this, [this](std::optional<LspHoverInfo> hover) {
      this->lsp_hover = std::move(hover);
    });
  }
}

void Editor::RequestReferences()
{
  if (LspClient *lsp_client = GetLSP(); lsp_client) {
    this->lsp_references = std::nullopt;
    lsp_client->SendReqReferences({
      .text_document_uri = file_target.filename,
      .cursor_line = cursor_a.line,
      .cursor_column = cursor_a.column,
      .include_declaration = true
    }, this, [this](std::vector<LspLocation> references) {
      this->lsp_references = std::move(references);
    });
  }
}

void Editor::RequestCodeActions()
{
  if (LspClient *lsp_client = GetLSP(); lsp_client) {
    this->lsp_code_actions = std::nullopt;
    I64 start_l = std::min(cursor_a.line, cursor_b.line);
    I64 end_l = std::max(cursor_a.line, cursor_b.line);
    I64 start_c = (cursor_a.line <= cursor_b.line) ? cursor_a.column : cursor_b.column;
    I64 end_c = (cursor_a.line >= cursor_b.line) ? cursor_a.column : cursor_b.column;
    lsp_client->SendReqCodeAction({
      .text_document_uri = file_target.filename,
      .start_line = start_l,
      .start_column = start_c,
      .end_line = end_l,
      .end_column = end_c
    }, this, [this](std::vector<LspCodeAction> actions) {
      this->lsp_code_actions = std::move(actions);
    });
  }
}

void Editor::RequestCodeActionPreview()
{
  LspClient *lsp_client = GetLSP();
  if (!lsp_client) return;
  I32 line = cursor_a.line;
  if (line < 0 || line >= (I32)buffer.lines.size()) return;
  this->code_action_preview_line = line;
  I32 line_len = (I32)buffer.lines[line].data.size();
  lsp_client->SendReqCodeAction({
    .text_document_uri = file_target.filename,
    .start_line = line,
    .start_column = 0,
    .end_line = line,
    .end_column = line_len
  }, this, [this, line](std::vector<LspCodeAction> actions) {
    this->lsp_code_action_preview = std::move(actions);
    this->code_action_preview_line = line;
  });
}

void Editor::ClearCodeActionPreview()
{
  this->lsp_code_action_preview = std::nullopt;
  this->code_action_preview_line = -1;
}

bool Editor::HasCodeActionLightbulb() const
{
  return lsp_code_action_preview && !lsp_code_action_preview->empty()
      && code_action_preview_line == cursor_a.line;
}

bool Editor::OpenCodeActionsFromPreview()
{
  if (!HasCodeActionLightbulb()) return false;
  // Hand the fetched actions to the menu the same way RequestCodeActions would,
  // without a second round trip; the window opens the menu next frame.
  this->lsp_code_actions = this->lsp_code_action_preview;
  return true;
}

bool Editor::HitTestLightbulb(ResourcePack &resources, F32 x, F32 y) const
{
  if (!HasCodeActionLightbulb() || buffer.lines.empty()) return false;
  // The bulb sits in the breakpoint column (leftmost) of the current line.
  F32 band_left = rect.x;
  F32 band_right = rect.x + BREAKPOINT_COLUMN_W;
  if (x < band_left || x >= band_right) return false;

  TTF_Font *font = resources.GetFont("font.code");
  F32 line_height = (font ? TTF_GetFontSize(font) : 16.0f) * 1.5f;
  if (line_height <= 0.0f) return false;

  I32 line = (I32)std::floor((y - TextRect().y + view.scroll) / line_height);
  return line == cursor_a.line;
}

void Editor::RequestRename(const std::string &new_name)
{
  if (LspClient *lsp_client = GetLSP(); lsp_client) {
    this->lsp_rename = std::nullopt;
    lsp_client->SendReqRename({
      .text_document_uri = file_target.filename,
      .cursor_line = cursor_a.line,
      .cursor_column = cursor_a.column,
      .new_name = new_name
    }, this, [this](std::optional<LspWorkspaceEdit> edit) {
      this->lsp_rename = std::move(edit);
    });
  }
}

// Asks for the whole document formatted, with its indentation; the edits
// go to on_result.
static
auto _EdSendFormatting(Editor &editor, LspClient &lsp_client, LspOnResult<std::vector<LspTextEdit>> on_result) -> UZ
{
  bool insert_spaces = (editor.doc_info.indent_style == DocIndentStyle::SPACES);
  // Tabs are as wide as they're drawn; DocDetect gives a size only to spaces.
  int tab_size = !insert_spaces ? editor.res->tab_width
               : (editor.doc_info.indent_size > 0) ? editor.doc_info.indent_size : 2;
  return lsp_client.SendReqFormatting({
    .text_document_uri = editor.file_target.filename,
    .tab_size = tab_size,
    .insert_spaces = insert_spaces
  }, &editor, std::move(on_result));
}

void Editor::RequestFormatting()
{
  if (LspClient *lsp_client = GetLSP(); lsp_client) {
    // Applied as it comes: it's for this document, at the version it was
    // asked about (LspClient drops it if the text has changed since).
    _EdSendFormatting(*this, *lsp_client, [this](std::vector<LspTextEdit> edits) {
      this->ApplyTextEdits(std::move(edits));
    });
  } else if (this->extension && this->ext_state) {
    auto doc = _EdMakeDocInfo(*this);
    auto edits = this->extension->Format(*this->ext_state, doc);
    if (!edits.empty()) {
      this->ApplyTextEdits(std::move(edits));
    }
  }
}

bool Editor::FormatNow(int timeout_ms)
{
  LspClient *lsp_client = GetLSP();
  // A server still starting would only answer after the wait is over.
  if (!lsp_client || lsp_client->state != LspState::INIT_DONE || lsp_client->json_rpc.HasExited()) {
    return false;
  }

  bool answered = false;
  UZ id = _EdSendFormatting(*this, *lsp_client, [this, &answered](std::vector<LspTextEdit> edits) {
    answered = true;
    this->ApplyTextEdits(std::move(edits));
  });
  // Pumps just this server: the answer is all that's waited for, and other
  // servers' answers keep until the next frame.
  auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (!answered && std::chrono::steady_clock::now() < deadline) {
    lsp_client->Update();
    if (!answered) SDL_Delay(1);
  }
  if (!answered) {
    // Too late to be part of this save; and on_result points at this frame.
    lsp_client->CancelRequest(id);
  }
  return answered;
}

bool Editor::SaveFormatted()
{
  if (this->file_target.is_file && this->lsp_service.FormatOnSave(this->file_target.filename)) {
    if (!this->FormatNow(FORMAT_ON_SAVE_TIMEOUT_MS)) {
      Doctor::LogInfo("Format on save: no formatting from the language server; saving as is");
    }
  }
  if (this->file_target.is_file && save_options_for) {
    SaveOptions options = save_options_for(*this);
    this->ApplySaveTransforms(options);
    if (options.line_ending) this->doc_info.line_ending = *options.line_ending;
  }
  return this->Save();
}

void Editor::ApplySaveTransforms(const SaveOptions &options)
{
  if (!this->IsEditable()) return;

  // The ranges to cut, then the break to add, all worked out from the text as
  // it is now.
  std::vector<BufferRange> trims;
  if (options.trim_trailing_whitespace) {
    for (I32 line = 0; line < (I32)buffer.lines.size(); line++) {
      const std::string &text = buffer.lines[line].data;
      size_t keep = text.find_last_not_of(" \t");
      keep = keep == std::string::npos ? 0 : keep + 1;
      if (keep < text.size()) trims.push_back({{line, (I32)keep}, {line, (I32)text.size()}});
    }
  }
  I32 last = (I32)buffer.lines.size() - 1;
  bool trims_last = !trims.empty() && trims.back().from.line == last;
  // A last line that is only whitespace trims to nothing, which already is a
  // final line break; an empty file stays empty.
  bool last_ends_text = last > 0 || !buffer.lines[last].data.empty();
  bool last_has_text = trims_last ? trims.back().from.column > 0 : !buffer.lines[last].data.empty();
  bool add_newline = options.insert_final_newline && last_ends_text && last_has_text;
  if (trims.empty() && !add_newline) return;

  std::vector<CursorPair> cursors = GetAllCursors();
  BufferCurs end = {last, trims_last ? trims.back().from.column : (I32)buffer.lines[last].data.size()};
  _EdStage(*this);
  // Last to first, so no cut moves the ones before it; the break goes after
  // the last line's own cut.
  for (auto it = trims.rbegin(); it != trims.rend(); ++it) {
    _EdDo(*this, TxtAction{ .type = TxtAction::Type::REMOVE, .range = *it, .txt = buffer.GetRange(*it) });
  }
  if (add_newline) {
    _EdDo(*this, TxtAction{ .type = TxtAction::Type::INSERT, .range = { end, end }, .txt = "\n" });
  }

  // Each edit leaves the cursor at its own place: put them back.
  for (CursorPair &cp : cursors) {
    cp.active = buffer.SanitizeCursor(cp.active);
    cp.anchor = buffer.SanitizeCursor(cp.anchor);
  }
  cursor_a = cursors[0].active;
  cursor_b = cursors[0].anchor;
  extra_cursors.assign(cursors.begin() + 1, cursors.end());
}

void Editor::ApplyEditsAsOneStep(std::vector<LspTextEdit> edits)
{
  if (edits.empty() || this->read_only) return;
  std::sort(edits.begin(), edits.end(), [](const LspTextEdit &a, const LspTextEdit &b) {
    if (a.start_line != b.start_line) return a.start_line > b.start_line;
    return a.start_col > b.start_col;
  });
  _EdStage(*this);
  for (const auto &edit : edits) {
    BufferCurs from = { (int)edit.start_line, (int)edit.start_col };
    BufferCurs to = { (int)edit.end_line, (int)edit.end_col };
    if (!buffer.CursorsEqual(from, to)) {
      BufferRange r = {from, to};
      if (r.from > r.to) std::swap(r.from, r.to);
      _EdDo(*this, TxtAction{ .type = TxtAction::Type::REMOVE, .range = r, .txt = buffer.GetRange(r) });
    }
    if (!edit.new_text.empty()) {
      _EdDo(*this, TxtAction{ .type = TxtAction::Type::INSERT, .range = { from, from }, .txt = edit.new_text });
    }
  }
  _EdStage(*this);  // what's typed next is a step of its own
}

void Editor::ApplyTextEdits(std::vector<LspTextEdit> edits)
{
  if (edits.empty()) return;
  this->ApplyEditsAsOneStep(std::move(edits));
  // Edits from formatting or a rename aren't typing: no completions popup.
  enable_completions = false;
  lsp_completions.clear();
  _EdFocusCursor(*this);
}

void Editor::UpdateSymbolHighlights(U64 now)
{
  auto &state = this->highlight_state;
  LspClient *lsp_client = this->GetLSP();
  // Only for a plain cursor in a file the server reads.
  bool wanted = lsp_client && lsp_client->state == LspState::INIT_DONE && lsp_client->can_highlight &&
                this->file_target.is_file && !this->is_diff && Buffer::CursorsEqual(cursor_a, cursor_b) &&
                this->extra_cursors.empty();
  auto &wait = state.wait;
  if (!wanted) {
    this->lsp_highlights.clear();
    wait.asked = false;
    return;
  }

  if (!Buffer::CursorsEqual(cursor_a, state.cursor) || buffer.revision != wait.revision) {
    bool edited = buffer.revision != wait.revision;
    bool on_one = std::any_of(lsp_highlights.begin(), lsp_highlights.end(), [&](const LspHighlight &h) {
      BufferCurs from = {(int)h.start_line, (int)h.start_col}, to = {(int)h.end_line, (int)h.end_col};
      return from <= cursor_a && cursor_a <= to;
    });
    if (edited || !on_one) this->lsp_highlights.clear();
    state.cursor = cursor_a;
    wait.revision = buffer.revision;
    wait.Restart(now);
  }

  if (wait.Due(now, highlight_delay_ms)) {
    wait.asked = true;
    // A newer request supersedes this one (same owner), so an answer is
    // always about where the cursor last rested.
    lsp_client->SendReqDocumentHighlight({
      .text_document_uri = file_target.filename,
      .cursor_line = cursor_a.line,
      .cursor_column = cursor_a.column,
    }, this, [this, revision = buffer.revision](std::vector<LspHighlight> highlights) {
      if (buffer.revision == revision) this->lsp_highlights = std::move(highlights);
    });
  }
}

void Editor::UpdateSemanticTokens(U64 now)
{
  auto &wait = this->semantic_tokens_state;
  LspClient *lsp_client = this->GetLSP();
  bool wanted = lsp_client && lsp_client->state == LspState::INIT_DONE && lsp_client->can_semantic_tokens &&
                this->file_target.is_file && !this->is_diff;
  if (!wanted) {
    this->lsp_semantic_tokens.clear();
    this->semantic_highlight_valid = false;
    wait.asked = false;
    return;
  }

  if (buffer.revision != wait.revision) {
    wait.revision = buffer.revision;
    wait.Restart(now);
  }

  if (wait.Due(now, semantic_tokens_delay_ms)) {
    wait.asked = true;
    lsp_client->SendReqSemanticTokensFull(file_target.filename, this,
      [this, revision = buffer.revision](std::vector<LspSemanticToken> tokens) {
        if (buffer.revision == revision) {
          this->lsp_semantic_tokens = std::move(tokens);
          this->lsp_semantic_tokens_revision = revision;
          this->semantic_highlight_valid = false;
        }
      });
  }
}

void Editor::UpdateInlayHints(U64 now, I64 visible_top_line, I64 visible_bot_line)
{
  auto &state = this->inlay_hints_state;
  auto &wait = state.wait;
  LspClient *lsp_client = this->GetLSP();
  bool wanted = lsp_client && lsp_client->state == LspState::INIT_DONE && lsp_client->can_inlay_hints &&
                this->file_target.is_file && !this->is_diff;
  if (!wanted) {
    this->lsp_inlay_hints.clear();
    wait.asked = false;
    return;
  }

  if (buffer.revision != wait.revision ||
      visible_top_line != state.top_line ||
      visible_bot_line != state.bot_line) {
    wait.revision = buffer.revision;
    state.top_line = visible_top_line;
    state.bot_line = visible_bot_line;
    wait.Restart(now);
  }

  if (wait.Due(now, inlay_hints_delay_ms)) {
    wait.asked = true;
    lsp_client->SendReqInlayHint({
      .text_document_uri = file_target.filename,
      .start_line = std::max<I64>(0, visible_top_line - 10),
      .start_column = 0,
      .end_line = visible_bot_line + 10,
      .end_column = 0,
    }, this, [this, revision = buffer.revision](std::vector<LspInlayHint> hints) {
      if (buffer.revision == revision) {
        this->lsp_inlay_hints = std::move(hints);
        this->lsp_inlay_hints_revision = revision;
      }
    });
  }
}

void Editor::RequestSignatureHelp(std::string_view trigger_char)
{
  if (LspClient *lsp_client = GetLSP(); lsp_client) {
    this->lsp_signature_help = std::nullopt;
    lsp_client->SendReqSignatureHelp({
      .text_document_uri = file_target.filename,
      .cursor_line = cursor_a.line,
      .cursor_column = cursor_a.column,
      .trigger_char = std::string(trigger_char),
      .is_retrigger = this->show_signature_help
    }, this, [this](std::optional<LspSignatureHelp> help) {
      this->lsp_signature_help = std::move(help);
    });
    this->show_signature_help = true;
  }
}

bool Editor::ExecuteExtensionCommand(std::string_view cmd)
{
  if (this->extension && this->ext_state) {
    auto doc = _EdMakeDocInfo(*this);
    return this->extension->ExecuteCommand(*this->ext_state, doc, cmd);
  }
  return false;
}

auto Editor::GetAllCursors() const -> std::vector<CursorPair>
{
  std::vector<CursorPair> result;
  result.reserve(1 + extra_cursors.size());
  result.push_back({cursor_a, cursor_b});
  result.insert(result.end(), extra_cursors.begin(), extra_cursors.end());
  std::sort(result.begin(), result.end(), [](const CursorPair &a, const CursorPair &b) {
    return a.active < b.active;
  });
  return result;
}

void Editor::MergeCursors()
{
  if (extra_cursors.empty()) return;

  auto all = GetAllCursors();

  // Merge overlapping pairs: two cursors overlap if their selection ranges intersect
  std::vector<CursorPair> merged;
  merged.push_back(all[0]);
  for (size_t i = 1; i < all.size(); i++) {
    auto &prev = merged.back();
    BufferCurs prev_min = std::min(prev.active, prev.anchor);
    BufferCurs prev_max = std::max(prev.active, prev.anchor);
    BufferCurs cur_min = std::min(all[i].active, all[i].anchor);
    BufferCurs cur_max = std::max(all[i].active, all[i].anchor);

    if (cur_min <= prev_max) {
      // Overlapping — merge by extending the previous pair
      BufferCurs new_min = std::min(prev_min, cur_min);
      BufferCurs new_max = std::max(prev_max, cur_max);
      // Keep the active end as the further-out active position
      prev.active = new_max;
      prev.anchor = new_min;
    } else {
      merged.push_back(all[i]);
    }
  }

  // First element becomes the primary cursor
  cursor_a = merged[0].active;
  cursor_b = merged[0].anchor;
  extra_cursors.assign(merged.begin() + 1, merged.end());
}

void Editor::CollapseToSingleCursor()
{
  extra_cursors.clear();
}

void Editor::SetPluginDiagnostics(std::vector<LspDiagnostic> diags)
{
  this->plugin_diagnostics = std::move(diags);
}

void Editor::ClearPluginDiagnostics()
{
  this->plugin_diagnostics.clear();
  this->combined_diagnostics.clear();
}

const std::vector<LspDiagnostic>* Editor::GetDiagnostics() const
{
  LspClient *lsp = const_cast<Editor*>(this)->GetLSP();
  // This file's set: the client's `diagnostics` is only the latest publish,
  // which may be for another file the same server has open.
  const std::vector<LspDiagnostic> *lsp_diags = nullptr;
  if (lsp) {
    auto it = lsp->diagnostics_by_uri.find(NormalizePath(this->file_target.filename));
    if (it != lsp->diagnostics_by_uri.end() && it->second && !it->second->empty()) lsp_diags = it->second.get();
  }
  const std::vector<LspDiagnostic> *plug_diags = !this->plugin_diagnostics.empty() ? &this->plugin_diagnostics : nullptr;

  if (lsp_diags && plug_diags) {
    this->combined_diagnostics.clear();
    this->combined_diagnostics.reserve(lsp_diags->size() + plug_diags->size());
    this->combined_diagnostics.insert(this->combined_diagnostics.end(), lsp_diags->begin(), lsp_diags->end());
    this->combined_diagnostics.insert(this->combined_diagnostics.end(), plug_diags->begin(), plug_diags->end());
    return &this->combined_diagnostics;
  }
  if (lsp_diags) return lsp_diags;
  if (plug_diags) return plug_diags;
  return nullptr;
}

bool Editor::HasDiagnostics(int min_severity) const
{
  const std::vector<LspDiagnostic> *diags = GetDiagnostics();
  if (!diags) return false;
  for (const LspDiagnostic &d : *diags)
    if (d.severity <= min_severity) return true;
  return false;
}

bool Editor::JumpToDiagnostic(bool forward, int min_severity)
{
  const std::vector<LspDiagnostic> *diags = GetDiagnostics();
  if (!diags || diags->empty() || buffer.lines.empty()) return false;

  // Compare diagnostics by their start position, (line, col) lexicographically.
  auto before = [](UZ la, UZ ca, UZ lb, UZ cb) {
    return la < lb || (la == lb && ca < cb);
  };

  UZ cur_line = (UZ)std::max(0, cursor_a.line);
  UZ cur_col = (UZ)std::max(0, cursor_a.column);

  bool have_target = false, have_extreme = false;
  UZ tgt_l = 0, tgt_c = 0;     // nearest in the search direction
  UZ ext_l = 0, ext_c = 0;     // wrap target (first/last overall)

  for (const LspDiagnostic &d : *diags) {
    if (d.severity > min_severity) continue;
    UZ dl = d.line_start, dc = d.col_start;

    // Track the wrap target: the smallest (forward) or largest (backward).
    if (!have_extreme
        || (forward ? before(dl, dc, ext_l, ext_c) : before(ext_l, ext_c, dl, dc))) {
      ext_l = dl; ext_c = dc; have_extreme = true;
    }

    // Track the nearest one strictly past the cursor in the search direction.
    bool past = forward ? before(cur_line, cur_col, dl, dc)
                        : before(dl, dc, cur_line, cur_col);
    if (!past) continue;
    if (!have_target
        || (forward ? before(dl, dc, tgt_l, tgt_c) : before(tgt_l, tgt_c, dl, dc))) {
      tgt_l = dl; tgt_c = dc; have_target = true;
    }
  }

  if (!have_extreme) return false;  // nothing matched the severity filter
  UZ go_l = have_target ? tgt_l : ext_l;  // wrap when there is none past the cursor
  UZ go_c = have_target ? tgt_c : ext_c;

  // Clamp to the live buffer: a diagnostic can lag an edit and point past EOF.
  I32 line = std::min((I32)go_l, (I32)buffer.lines.size() - 1);
  if (line < 0) line = 0;
  I32 col = std::min((I32)go_c, (I32)buffer.lines[line].data.size());
  if (col < 0) col = 0;

  this->cursor_a = this->cursor_b = {line, col};
  this->extra_cursors.clear();
  _EdFocusCursor(*this);
  return true;
}

void Editor::SetPluginDecorations(std::vector<Decoration> decs)
{
  this->plugin_decorations = std::move(decs);
}

void Editor::ClearPluginDecorations()
{
  this->plugin_decorations.clear();
}

const std::vector<Decoration>* Editor::GetPluginDecorations() const
{
  return !this->plugin_decorations.empty() ? &this->plugin_decorations : nullptr;
}
