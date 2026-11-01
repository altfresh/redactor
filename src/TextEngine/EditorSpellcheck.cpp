// Editor's spellcheck: which parts of the text are prose, checking them a few
// lines at a time as they come into view, and moving between misspellings.
// The words and the rules are SpellChecker's.
#include "Editor.hpp"
#include "TextEngine/SpellChecker.hpp"
#include <algorithm>

using _EdSpans = std::vector<std::pair<I32, I32>>;  // column spans [start, end) of one line

// A text this editor shows and edits (not a tab another view draws, a diff, a
// review or a table), with spellcheck on.
static bool _EdSpellchecks(const Editor &ed)
{
  return ed.spellcheck && Editor::spell_checker && !ed.IsSpecialTab() && !ed.is_diff && !ed.read_only &&
         !ed.review && !ed.image_view && !ed.hex_view && !ed.table_view && !ed.CanShowTable();
}

const std::vector<SpellMark> &Editor::SpellMarks() const
{
  static const std::vector<SpellMark> none;
  return _EdSpellchecks(*this) ? this->spell_state.marks : none;
}

// Forgets what was found if the text or the words changed since; false (and
// nothing kept) while the editor isn't spellchecked or there are no words yet.
static bool _EdSpellSync(Editor &ed)
{
  auto &state = ed.spell_state;
  if (!_EdSpellchecks(ed)) {
    state.marks.clear();
    state.checked.clear();
    return false;
  }
  SpellChecker &checker = *Editor::spell_checker;
  checker.LoadLazily();
  if (state.buffer_revision != ed.buffer.revision || state.words_revision != checker.Revision() ||
      state.checked.size() != ed.buffer.lines.size()) {
    state.marks.clear();
    state.checked.assign(ed.buffer.lines.size(), 0);
    state.buffer_revision = ed.buffer.revision;
    state.words_revision = checker.Revision();
  }
  return checker.HasDictionary();
}

// `spans` without columns [from, to).
static void _EdSpansCut(_EdSpans &spans, I32 from, I32 to)
{
  _EdSpans out;
  for (auto [start, end] : spans) {
    if (to <= start || from >= end) {
      out.push_back({start, end});
      continue;
    }
    if (start < from) out.push_back({start, from});
    if (to < end) out.push_back({to, end});
  }
  spans = std::move(out);
}

// The prose of lines [from, to], as spans of each line (spans[line - from]): a
// file without a highlighter is all prose; Markdown is, but for its code (spans,
// blocks) and link targets; anything else has its comments.
static void _EdProseSpans(Editor &ed, I32 from, I32 to, std::vector<_EdSpans> &spans)
{
  spans.assign(to - from + 1, {});
  auto line_end = [&](I32 line) { return (I32)ed.buffer.lines[line].length; };
  if (!ed.extension || !ed.ext_state) {
    for (I32 l = from; l <= to; l++) spans[l - from] = {{0, line_end(l)}};
    return;
  }

  // Each line's part of a range.
  auto each_line = [&](const BufferRange &r, auto &&fn) {
    for (I32 l = std::max(from, r.from.line); l <= std::min(to, r.to.line); l++) {
      I32 start = l == r.from.line ? r.from.column : 0;
      I32 end = l == r.to.line ? r.to.column : line_end(l);
      if (start < end) fn(l, start, end);
    }
  };
  DocumentInfo doc = _EdMakeDocInfo(ed);
  if (ed.is_markdown) {
    for (I32 l = from; l <= to; l++) spans[l - from] = {{0, line_end(l)}};
    for (const BufferRange &r : ed.extension->GetCaptureRanges(*ed.ext_state, doc, {"text.literal", "text.uri"}, from, to)) {
      each_line(r, [&](I32 l, I32 start, I32 end) { _EdSpansCut(spans[l - from], start, end); });
    }
    return;
  }
  for (const BufferRange &r : ed.extension->GetCaptureRanges(*ed.ext_state, doc, {"comment"}, from, to)) {
    each_line(r, [&](I32 l, I32 start, I32 end) { spans[l - from].push_back({start, end}); });
  }
  // A comment can be captured twice (nested patterns): one span for both.
  for (_EdSpans &line : spans) {
    std::sort(line.begin(), line.end());
    _EdSpans merged;
    for (auto span : line) {
      if (!merged.empty() && span.first <= merged.back().second) merged.back().second = std::max(merged.back().second, span.second);
      else merged.push_back(span);
    }
    line = std::move(merged);
  }
}

// The column of byte `byte` of a line's text.
static I32 _EdColumnOfByte(const BufferLine &line, I32 byte)
{
  if (line.length == line.data.size()) return byte;  // ASCII
  I32 column = 0;
  for (I32 b = 0; b < byte && b < (I32)line.data.size(); b++) column += ((unsigned char)line.data[b] & 0xC0) != 0x80;
  return column;
}

// Checks those of lines [from, to] not checked yet, adding their misspellings
// to the marks. Lines go to the extension in runs, so a file's comments are
// found with one query per run.
static void _EdSpellCheckLines(Editor &ed, I32 from, I32 to)
{
  auto &state = ed.spell_state;
  from = std::max(from, 0);
  to = std::min(to, (I32)state.checked.size() - 1);
  const SpellChecker &checker = *Editor::spell_checker;
  std::vector<_EdSpans> spans;
  for (I32 l = from; l <= to;) {
    if (state.checked[l]) {
      l++;
      continue;
    }
    I32 run_end = l;
    while (run_end < to && !state.checked[run_end + 1]) run_end++;

    _EdProseSpans(ed, l, run_end, spans);
    std::vector<SpellMark> found;
    for (I32 i = l; i <= run_end; i++) {
      const BufferLine &line = ed.buffer.lines[i];
      for (auto [start, end] : spans[i - l]) {
        std::string_view text = ed.buffer.GetLineText(i, start, end);
        if (text.empty()) continue;
        I32 base = (I32)(text.data() - line.data.data());
        for (SpellRange r : checker.CheckLine(text)) {
          found.push_back({i, _EdColumnOfByte(line, base + r.col_start), _EdColumnOfByte(line, base + r.col_end)});
        }
      }
      state.checked[i] = 1;
    }
    // The run had no marks: they go in between the lines before and after it.
    auto at = std::lower_bound(state.marks.begin(), state.marks.end(), l,
                               [](const SpellMark &m, I32 line) { return m.line < line; });
    state.marks.insert(at, found.begin(), found.end());
    l = run_end + 1;
  }
}

void Editor::UpdateSpellcheck(TextViewInfo &view_info, ResourcePack &resources)
{
  if (!_EdSpellSync(*this)) return;
  // The lines in view, and some around them for a small scroll.
  static constexpr I32 MARGIN = 10;
  I32 top = view_info.Map(resources, {this->rect.x, this->rect.y}).cursor.line;
  I32 bottom = view_info.Map(resources, {this->rect.x, this->rect.y + this->rect.h}).cursor.line;
  _EdSpellCheckLines(*this, top - MARGIN, bottom + MARGIN);
}

auto Editor::MisspellingAt(BufferCurs at) -> std::optional<SpellMark>
{
  if (!_EdSpellSync(*this) || at.line < 0 || at.line >= (I32)this->buffer.lines.size()) return std::nullopt;
  _EdSpellCheckLines(*this, at.line, at.line);
  for (const SpellMark &m : this->spell_state.marks) {
    if (m.line == at.line && m.col_start <= at.column && at.column <= m.col_end) return m;
  }
  return std::nullopt;
}

bool Editor::NextMisspelling(bool forward)
{
  if (!_EdSpellSync(*this)) return false;
  // Lines are checked a chunk at a time on the way, until a mark turns up.
  static constexpr I32 CHUNK = 256;
  const std::vector<SpellMark> &marks = this->spell_state.marks;
  I32 line_count = (I32)this->buffer.lines.size();
  BufferCurs lo = std::min(this->cursor_a, this->cursor_b);
  BufferCurs hi = std::max(this->cursor_a, this->cursor_b);
  // The first mark starting at or after `at`.
  auto first_from = [&](BufferCurs at) {
    return std::lower_bound(marks.begin(), marks.end(), at,
                            [](const SpellMark &m, BufferCurs c) { return BufferCurs{m.line, m.col_start} < c; });
  };

  std::optional<SpellMark> target;
  if (forward) {
    for (I32 l = hi.line; l < line_count && !target; l += CHUNK) {
      _EdSpellCheckLines(*this, l, l + CHUNK - 1);
      auto it = first_from(hi);
      if (it != marks.end() && it->line < l + CHUNK) target = *it;
    }
    for (I32 l = 0; l <= hi.line && !target; l += CHUNK) {  // around from the top
      _EdSpellCheckLines(*this, l, l + CHUNK - 1);
      if (!marks.empty() && marks.front().line < l + CHUNK) target = marks.front();
    }
  } else {
    for (I32 l = lo.line; l >= 0 && !target; l -= CHUNK) {
      _EdSpellCheckLines(*this, l - CHUNK + 1, l);
      auto it = first_from(lo);
      if (it != marks.begin() && std::prev(it)->line > l - CHUNK) target = *std::prev(it);
    }
    for (I32 l = line_count - 1; l >= lo.line && !target; l -= CHUNK) {  // around from the bottom
      _EdSpellCheckLines(*this, l - CHUNK + 1, l);
      if (!marks.empty() && marks.back().line > l - CHUNK) target = marks.back();
    }
  }
  if (!target) return false;
  this->cursor_b = {target->line, target->col_start};
  this->cursor_a = {target->line, target->col_end};
  _EdFocusCursor(*this);
  return true;
}
