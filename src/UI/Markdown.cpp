#include "Markdown.hpp"
#include "Basics/Fnv64.hpp"
#include "Basics/Math.hpp"
#include "md4c.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <unordered_map>
#include <vector>

// --- Parsing -----------------------------------------------------------------

namespace {

struct MdParser
{
  struct List
  {
    bool ordered;
    unsigned next;
    char delimiter;
    bool tight;
  };

  MdDoc doc;
  std::vector<List> lists;
  int quote = 0;
  std::string pending_marker; // a list item's marker, for the item's first block
  int open = -1;              // the block receiving text, -1: none yet
  bool in_code_block = false;
  int table = -1;             // the table block being filled
  bool in_cell = false;
  int bold = 0, italic = 0, code = 0, strike = 0;
  int link = -1;
  // What the open paragraph holds so far: nothing yet, one image and nothing
  // else (lone_link, its links index), or other content. Only a paragraph
  // md4c opens starts at NONE; it becomes an IMAGE block if it ends as IMAGE.
  enum class Lone { NONE, IMAGE, OTHER } lone = Lone::OTHER;
  int lone_link = -1;
  // The source md4c parses: its text pointers point into it, and line_starts
  // holds where each line begins.
  const MD_CHAR *source = nullptr;
  size_t source_size = 0;
  std::vector<size_t> line_starts;
  int next_line = -1; // a text block made later (a tight item's text) starts on this line

  auto Style() const -> U8
  {
    U8 style = MD_PLAIN;
    if (bold) style |= MD_BOLD;
    if (italic) style |= MD_ITALIC;
    if (code) style |= MD_CODE;
    if (strike) style |= MD_STRIKE;
    if (link >= 0) style |= MD_LINK;
    return style;
  }

  auto Begin(MdBlockKind kind) -> MdBlock &
  {
    // A list item whose first block isn't text: its marker gets a line of its own.
    if (!this->pending_marker.empty() && kind != MdBlockKind::PARAGRAPH && kind != MdBlockKind::HEADING) {
      this->Begin(MdBlockKind::PARAGRAPH);
    }
    MdBlock block;
    block.kind = kind;
    block.source_line = this->next_line;
    this->next_line = -1;
    block.indent = (int)this->lists.size();
    block.quote = this->quote;
    block.tight = !this->lists.empty() && this->lists.back().tight;
    block.marker = std::move(this->pending_marker);
    this->pending_marker.clear();
    this->doc.blocks.push_back(std::move(block));
    this->open = (int)this->doc.blocks.size() - 1;
    return this->doc.blocks.back();
  }

  auto Close() -> void
  {
    this->open = -1;
  }

  // Notes the line `text` starts on, if md4c handed out a pointer into the
  // source (the text it made itself doesn't point there). A block's first
  // text is where it starts.
  auto Locate(const MD_CHAR *text) -> void
  {
    uintptr_t offset = (uintptr_t)text - (uintptr_t)this->source;
    if (offset >= this->source_size) return;
    int line = (int)(std::upper_bound(this->line_starts.begin(), this->line_starts.end(), (size_t)offset) -
                     this->line_starts.begin()) - 1;
    if (this->open >= 0) {
      MdBlock &block = this->doc.blocks[this->open];
      if (block.source_line < 0) block.source_line = line;
    } else if (!this->in_cell && this->next_line < 0) {
      this->next_line = line;
    }
  }

  // Where inline text goes: the current table cell or text block.
  auto Runs() -> std::vector<MdRun> &
  {
    if (this->in_cell && this->table >= 0) {
      return this->doc.blocks[this->table].rows.back().back();
    }
    if (this->open < 0) this->Begin(MdBlockKind::PARAGRAPH); // text straight inside a tight list item
    return this->doc.blocks[this->open].runs;
  }

  auto AddText(std::string_view text) -> void
  {
    if (text.empty()) return;
    if (this->lone == Lone::NONE || (this->lone == Lone::IMAGE && this->link != this->lone_link)) {
      this->lone = Lone::OTHER;
    }
    std::vector<MdRun> &runs = this->Runs();
    U8 style = this->Style();
    if (!runs.empty() && runs.back().style == style && runs.back().link == this->link) {
      runs.back().text += text;
    } else {
      runs.push_back({std::string(text), style, this->link});
    }
  }
};

auto _MdAttr(const MD_ATTRIBUTE &attr) -> std::string
{
  return attr.text ? std::string(attr.text, attr.size) : std::string();
}

auto _MdEntity(std::string_view entity) -> std::string
{
  if (entity == "&amp;") return "&";
  if (entity == "&lt;") return "<";
  if (entity == "&gt;") return ">";
  if (entity == "&quot;") return "\"";
  if (entity == "&apos;") return "'";
  if (entity == "&nbsp;") return " ";
  if (entity.size() > 3 && entity[1] == '#') {
    bool hex = entity[2] == 'x' || entity[2] == 'X';
    std::string digits(entity.substr(hex ? 3 : 2, entity.size() - (hex ? 4 : 3)));
    unsigned long cp = strtoul(digits.c_str(), nullptr, hex ? 16 : 10);
    std::string out;
    if (cp == 0 || cp > 0x10FFFF) return "\xEF\xBF\xBD";
    if (cp < 0x80) {
      out += (char)cp;
    } else if (cp < 0x800) {
      out += (char)(0xC0 | (cp >> 6));
      out += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      out += (char)(0xE0 | (cp >> 12));
      out += (char)(0x80 | ((cp >> 6) & 0x3F));
      out += (char)(0x80 | (cp & 0x3F));
    } else {
      out += (char)(0xF0 | (cp >> 18));
      out += (char)(0x80 | ((cp >> 12) & 0x3F));
      out += (char)(0x80 | ((cp >> 6) & 0x3F));
      out += (char)(0x80 | (cp & 0x3F));
    }
    return out;
  }
  return std::string(entity);
}

int _MdEnterBlock(MD_BLOCKTYPE type, void *detail, void *userdata)
{
  MdParser &p = *(MdParser *)userdata;
  switch (type) {
  case MD_BLOCK_QUOTE:
    p.Close();
    p.quote++;
    break;
  case MD_BLOCK_UL: {
    p.Close();
    auto *ul = (MD_BLOCK_UL_DETAIL *)detail;
    p.lists.push_back({false, 0, 0, ul->is_tight != 0});
    break;
  }
  case MD_BLOCK_OL: {
    p.Close();
    auto *ol = (MD_BLOCK_OL_DETAIL *)detail;
    p.lists.push_back({true, ol->start, ol->mark_delimiter, ol->is_tight != 0});
    break;
  }
  case MD_BLOCK_LI: {
    p.Close();
    auto *li = (MD_BLOCK_LI_DETAIL *)detail;
    if (li->is_task) {
      p.pending_marker = (li->task_mark == ' ') ? "[ ]" : "[x]";
    } else if (!p.lists.empty() && p.lists.back().ordered) {
      p.pending_marker = std::to_string(p.lists.back().next++) + p.lists.back().delimiter;
    } else {
      p.pending_marker = "\xE2\x80\xA2"; // •
    }
    break;
  }
  case MD_BLOCK_HR:
    p.Close();
    p.Begin(MdBlockKind::RULE);
    p.Close();
    break;
  case MD_BLOCK_H:
    p.Close();
    p.Begin(MdBlockKind::HEADING).heading = (int)((MD_BLOCK_H_DETAIL *)detail)->level;
    break;
  case MD_BLOCK_CODE:
    p.Close();
    p.Begin(MdBlockKind::CODE).lang = _MdAttr(((MD_BLOCK_CODE_DETAIL *)detail)->lang);
    p.in_code_block = true;
    break;
  case MD_BLOCK_HTML:
    p.Close();
    p.Begin(MdBlockKind::CODE);
    p.in_code_block = true;
    break;
  case MD_BLOCK_P:
    p.Close();
    p.Begin(MdBlockKind::PARAGRAPH);
    p.lone = MdParser::Lone::NONE;
    break;
  case MD_BLOCK_TABLE:
    p.Close();
    p.Begin(MdBlockKind::TABLE);
    p.table = p.open;
    break;
  case MD_BLOCK_TR:
    if (p.table >= 0) p.doc.blocks[p.table].rows.emplace_back();
    break;
  case MD_BLOCK_TH:
  case MD_BLOCK_TD:
    if (p.table >= 0 && !p.doc.blocks[p.table].rows.empty()) {
      p.doc.blocks[p.table].rows.back().emplace_back();
      p.in_cell = true;
    }
    break;
  default:
    break;
  }
  return 0;
}

int _MdLeaveBlock(MD_BLOCKTYPE type, void */*detail*/, void *userdata)
{
  MdParser &p = *(MdParser *)userdata;
  switch (type) {
  case MD_BLOCK_QUOTE:
    p.Close();
    p.quote--;
    break;
  case MD_BLOCK_UL:
  case MD_BLOCK_OL:
    p.Close();
    if (!p.lists.empty()) p.lists.pop_back();
    break;
  case MD_BLOCK_LI:
    p.Close();
    p.pending_marker.clear(); // an empty item
    break;
  case MD_BLOCK_CODE:
  case MD_BLOCK_HTML:
    if (p.open >= 0) {
      std::string &code = p.doc.blocks[p.open].code;
      if (!code.empty() && code.back() == '\n') code.pop_back();
    }
    p.in_code_block = false;
    p.Close();
    break;
  case MD_BLOCK_P:
    // A paragraph of one image (not inside a link, as a badge is, nor in a
    // list item's first line, beside its marker) is an image block. Its runs
    // are the alt text, or the source when the alt is empty.
    if (p.lone == MdParser::Lone::IMAGE && p.open >= 0 && p.doc.blocks[p.open].marker.empty()) {
      MdBlock &block = p.doc.blocks[p.open];
      block.kind = MdBlockKind::IMAGE;
      block.src = p.doc.links[p.lone_link];
      if (block.runs.empty()) block.runs.push_back({block.src, MD_LINK, p.lone_link});
    }
    p.lone = MdParser::Lone::OTHER;
    p.Close();
    break;
  case MD_BLOCK_H:
    p.Close();
    break;
  case MD_BLOCK_TH:
  case MD_BLOCK_TD:
    p.in_cell = false;
    break;
  case MD_BLOCK_TABLE:
    p.table = -1;
    p.Close();
    break;
  default:
    break;
  }
  return 0;
}

int _MdEnterSpan(MD_SPANTYPE type, void *detail, void *userdata)
{
  MdParser &p = *(MdParser *)userdata;
  // Any span but the paragraph's first image (or one inside its alt text)
  // makes it more than an image.
  bool in_lone = p.lone == MdParser::Lone::IMAGE && p.link == p.lone_link;
  if (type == MD_SPAN_IMG && p.lone == MdParser::Lone::NONE && p.link < 0) {
    p.lone = MdParser::Lone::IMAGE;
    p.lone_link = (int)p.doc.links.size(); // the index it's about to get
  } else if (!in_lone) {
    p.lone = MdParser::Lone::OTHER;
  }
  switch (type) {
  case MD_SPAN_EM: p.italic++; break;
  case MD_SPAN_STRONG: p.bold++; break;
  case MD_SPAN_CODE: p.code++; break;
  case MD_SPAN_DEL: p.strike++; break;
  case MD_SPAN_LATEXMATH:
  case MD_SPAN_LATEXMATH_DISPLAY: p.code++; break;
  case MD_SPAN_A:
    p.doc.links.push_back(_MdAttr(((MD_SPAN_A_DETAIL *)detail)->href));
    p.link = (int)p.doc.links.size() - 1;
    break;
  case MD_SPAN_IMG:
    p.doc.links.push_back(_MdAttr(((MD_SPAN_IMG_DETAIL *)detail)->src));
    p.link = (int)p.doc.links.size() - 1;
    break;
  default:
    break;
  }
  return 0;
}

int _MdLeaveSpan(MD_SPANTYPE type, void */*detail*/, void *userdata)
{
  MdParser &p = *(MdParser *)userdata;
  switch (type) {
  case MD_SPAN_EM: p.italic--; break;
  case MD_SPAN_STRONG: p.bold--; break;
  case MD_SPAN_CODE: {
    // `src/main.cpp:12` in a reply: clickable, still looking like code.
    if (p.link < 0) {
      std::vector<MdRun> &runs = p.Runs();
      if (!runs.empty() && (runs.back().style & MD_CODE) && runs.back().link < 0 &&
          MdLooksLikePath(runs.back().text)) {
        p.doc.links.push_back(runs.back().text);
        runs.back().link = (int)p.doc.links.size() - 1;
      }
    }
    p.code--;
    break;
  }
  case MD_SPAN_DEL: p.strike--; break;
  case MD_SPAN_LATEXMATH:
  case MD_SPAN_LATEXMATH_DISPLAY: p.code--; break;
  case MD_SPAN_A:
  case MD_SPAN_IMG: p.link = -1; break;
  default:
    break;
  }
  return 0;
}

int _MdText(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size, void *userdata)
{
  MdParser &p = *(MdParser *)userdata;
  std::string_view view(text, size);
  if (size > 0) p.Locate(text);
  if (p.in_code_block) {
    if (p.open >= 0) p.doc.blocks[p.open].code += view;
    return 0;
  }
  switch (type) {
  case MD_TEXT_BR: p.AddText("\n"); break;
  case MD_TEXT_SOFTBR: p.AddText(" "); break;
  case MD_TEXT_NULLCHAR: p.AddText("\xEF\xBF\xBD"); break;
  case MD_TEXT_ENTITY: p.AddText(_MdEntity(view)); break;
  default: p.AddText(view); break;
  }
  return 0;
}

} // namespace

auto MdLooksLikePath(std::string_view text) -> bool
{
  if (text.size() < 3 || text.size() > 300) return false;
  if (text.rfind("http://", 0) == 0 || text.rfind("https://", 0) == 0) return false;
  for (char c : text) {
    if (c == ' ' || c == '\t' || c == '(' || c == ')' || c == '=' || c == '<' || c == '>' || c == '{' ||
        c == '}' || c == '[' || c == ']' || c == '"' || c == '\'' || c == ',' || c == ';' || c == '*' || c == '|') {
      return false;
    }
  }
  // Without a trailing :line[:col] or #Lline, it must end in ".ext".
  std::string_view path = text;
  size_t hash = path.find("#L");
  if (hash != std::string_view::npos) path = path.substr(0, hash);
  for (int i = 0; i < 2; i++) {
    size_t colon = path.rfind(':');
    if (colon == std::string_view::npos || colon + 1 >= path.size()) break;
    bool digits = std::all_of(path.begin() + colon + 1, path.end(), [](char c) { return c >= '0' && c <= '9'; });
    if (!digits) break;
    path = path.substr(0, colon);
  }
  size_t slash = path.find_last_of("/\\");
  std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
  size_t dot = name.rfind('.');
  if (dot == std::string_view::npos || dot == 0 || dot + 1 >= name.size() || name.size() - dot - 1 > 6) {
    return false;
  }
  if (path.find("::") != std::string_view::npos) return false; // C++ names
  return std::all_of(name.begin() + dot + 1, name.end(), [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
  });
}

// The parsed documents of the last few sources, most recent first. Matching is
// by hash, then by the full text, so a collision can't hand back another
// document.
auto MdParseCached(std::string_view text) -> RefCnt<const MdDoc>
{
  constexpr size_t CACHE_SIZE = 8;
  struct Entry {
    U64 hash;
    std::string source;
    RefCnt<const MdDoc> doc;
  };
  static std::vector<Entry> cache;

  U64 hash = Fnv64::HashStr(Fnv64::HashInit(), text);
  for (size_t i = 0; i < cache.size(); i++) {
    if (cache[i].hash == hash && cache[i].source == text) {
      std::rotate(cache.begin(), cache.begin() + i, cache.begin() + i + 1);
      return cache.front().doc;
    }
  }
  Entry entry{hash, std::string(text), RefCnt<const MdDoc>::Make(MdParse(text))};
  cache.insert(cache.begin(), std::move(entry));
  if (cache.size() > CACHE_SIZE) cache.pop_back();
  return cache.front().doc;
}

auto MdParse(std::string_view text) -> MdDoc
{
  MdParser parser;
  MD_PARSER md = {};
  md.flags = MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | MD_FLAG_TASKLISTS | MD_FLAG_PERMISSIVEURLAUTOLINKS |
             MD_FLAG_PERMISSIVEWWWAUTOLINKS | MD_FLAG_NOHTML;
  md.enter_block = _MdEnterBlock;
  md.leave_block = _MdLeaveBlock;
  md.enter_span = _MdEnterSpan;
  md.leave_span = _MdLeaveSpan;
  md.text = _MdText;
  parser.source = text.data();
  parser.source_size = text.size();
  parser.line_starts.push_back(0);
  for (size_t i = 0; i < text.size(); i++) {
    if (text[i] == '\n') parser.line_starts.push_back(i + 1);
  }
  md_parse(text.data(), (MD_SIZE)text.size(), &md, &parser);
  return std::move(parser.doc);
}

// --- Layout ------------------------------------------------------------------

namespace {

// The longest prefix of `text` (whole UTF-8 characters, at least one) no
// wider than `room`.
auto _MdFit(std::string_view text, U8 style, F32 room, const MdMeasure &measure) -> size_t
{
  std::vector<size_t> ends; // byte length of each prefix of 1, 2, ... characters
  for (size_t i = 1; i <= text.size(); i++) {
    if (i == text.size() || ((U8)text[i] & 0xC0) != 0x80) ends.push_back(i);
  }
  size_t lo = 0, hi = ends.size() - 1; // the answer is in [lo, hi]; lo always counts as fitting
  while (lo < hi) {
    size_t mid = (lo + hi + 1) / 2;
    if (measure(style, text.substr(0, ends[mid])) <= room) lo = mid;
    else hi = mid - 1;
  }
  return ends[lo];
}

struct MdFlow
{
  std::vector<MdLine> &out;
  const MdMeasure &measure;
  MdLine proto;
  MdLine line;
  F32 avail;
  F32 hang = 0;  // where wrapped lines start (after a list marker)
  F32 x = 0;
  size_t keep = 0; // segments not to merge into (the marker)
  bool has_text = false;
  bool next_hard = false; // the next Break is a line break in the text, not a wrap

  MdFlow(std::vector<MdLine> &lines_out, const MdMeasure &measure_fn, const MdLine &line_proto, F32 width)
    : out(lines_out), measure(measure_fn), proto(line_proto), line(line_proto), avail(width) {}

  auto Marker(const std::string &marker, U8 style) -> void
  {
    if (marker.empty()) return;
    this->line.segments.push_back({marker, style, -1, 0, style});
    this->hang = this->measure(style, marker + "  ");
    this->x = this->hang;
    this->keep = 1;
  }

  auto Break() -> void
  {
    this->out.push_back(std::move(this->line));
    this->line = this->proto;
    this->line.gap_before = 0;
    this->line.segments.clear();
    this->line.wrapped = true;
    this->line.hard_break = this->next_hard;
    this->next_hard = false;
    this->x = this->hang;
    this->keep = 0;
    this->has_text = false;
  }

  auto Add(std::string_view text, U8 style, U8 own, int link, F32 w) -> void
  {
    auto &segs = this->line.segments;
    if (segs.size() > this->keep && segs.back().style == style && segs.back().own == own && segs.back().link == link) {
      // Merged, the segment is measured whole: the parts' widths don't add up
      // to the width of the joined text (spaces and kerning), and the next
      // piece must start where the text really ends.
      segs.back().text += text;
      this->x = segs.back().x + this->measure(style, segs.back().text);
    } else {
      segs.push_back({std::string(text), style, link, this->x, own});
      this->x += w;
    }
    this->has_text = true;
  }

  auto Word(std::string_view word, U8 style, U8 own, int link) -> void
  {
    F32 w = this->measure(style, word);
    if (this->x + w > this->avail && this->has_text) this->Break();
    // Longer than a whole line: split it wherever it must.
    while (this->x + w > this->avail && !word.empty()) {
      size_t fit = _MdFit(word, style, this->avail - this->x, this->measure);
      this->Add(word.substr(0, fit), style, own, link, this->measure(style, word.substr(0, fit)));
      word.remove_prefix(fit);
      if (word.empty()) return;
      this->Break();
      w = this->measure(style, word);
    }
    this->Add(word, style, own, link, w);
  }

  auto Runs(const std::vector<MdRun> &runs, U8 extra) -> void
  {
    for (const MdRun &run : runs) {
      U8 style = run.style | extra;
      std::string_view text = run.text;
      size_t i = 0;
      while (i < text.size()) {
        if (text[i] == '\n') {
          this->next_hard = true;
          this->Break();
          i++;
        } else if (text[i] == ' ') {
          size_t end = text.find_first_not_of(' ', i);
          if (end == std::string_view::npos) end = text.size();
          // Spaces at the start of a line, or ones that would end it, aren't drawn.
          if (this->has_text) {
            F32 w = this->measure(style, text.substr(i, end - i));
            if (this->x + w <= this->avail) this->Add(text.substr(i, end - i), style, run.style, run.link, w);
          }
          i = end;
        } else {
          size_t end = text.find_first_of(" \n", i);
          if (end == std::string_view::npos) end = text.size();
          this->Word(text.substr(i, end - i), style, run.style, run.link);
          i = end;
        }
      }
    }
  }

  auto Finish() -> void
  {
    if (!this->line.segments.empty()) this->out.push_back(std::move(this->line));
  }
};

auto _MdCellWidth(const std::vector<MdRun> &cell, U8 extra, const MdMeasure &measure) -> F32
{
  F32 w = 0;
  for (const MdRun &run : cell) w += measure(run.style | extra, run.text);
  return w;
}

} // namespace

auto MdCodeLines(std::string_view code) -> std::vector<std::string>
{
  std::vector<std::string> lines;
  size_t start = 0;
  for (;;) {
    size_t nl = code.find('\n', start);
    std::string text(code.substr(start, nl == std::string_view::npos ? std::string_view::npos : nl - start));
    if (!text.empty() && text.back() == '\r') text.pop_back();
    for (size_t tab; (tab = text.find('\t')) != std::string::npos;) text.replace(tab, 1, "    ");
    lines.push_back(std::move(text));
    if (nl == std::string_view::npos) break;
    start = nl + 1;
  }
  return lines;
}

auto MdLayoutDoc(const MdDoc &doc, F32 width, const MdMeasure &measure, const MdLayoutStyle &style,
                 const MdImageSize &image_size) -> std::vector<MdLine>
{
  std::vector<MdLine> out;
  for (size_t b = 0; b < doc.blocks.size(); b++) {
    const MdBlock &block = doc.blocks[b];
    MdLine proto;
    proto.block = (int)b;
    proto.indent = block.indent * style.indent_step + block.quote * style.quote_step;
    proto.quote = block.quote;
    if (b > 0) {
      // Items of a tight list sit close together.
      bool tight = block.tight && block.indent > 0 && doc.blocks[b - 1].indent > 0;
      proto.gap_before = tight ? 2 : style.block_gap;
      // A section's heading stands apart from the text before it.
      if (block.kind == MdBlockKind::HEADING && block.heading <= 3) proto.gap_before = style.block_gap * 2;
    }
    F32 avail = Math::Max(width - proto.indent, 40.0f);

    switch (block.kind) {
    case MdBlockKind::PARAGRAPH:
    case MdBlockKind::HEADING: {
      U8 extra = MD_PLAIN;
      if (block.kind == MdBlockKind::HEADING) {
        extra = MD_BOLD;
        if (block.heading <= 3) extra |= (U8)(block.heading << 5); // MD_H1-MD_H3
      }
      proto.heading = block.heading;
      MdFlow flow(out, measure, proto, avail);
      flow.Marker(block.marker, extra);
      flow.Runs(block.runs, extra);
      flow.Finish();
      break;
    }
    case MdBlockKind::CODE: {
      proto.kind = MdLineKind::CODE;
      proto.code_block = (int)b;
      F32 code_avail = Math::Max(avail - style.code_padding * 2, 40.0f);
      std::vector<std::string> code_lines = MdCodeLines(block.code);
      bool first = true;
      for (size_t n = 0; n < code_lines.size(); n++) {
        std::string_view rest = code_lines[n];
        size_t col = 0;
        do {
          MdLine line = proto;
          if (!first) line.gap_before = 0;
          first = false;
          line.code_line = n;
          line.code_col = col;
          size_t fit = rest.empty() ? 0 : _MdFit(rest, MD_CODE, code_avail, measure);
          line.segments.push_back({rest.empty() ? std::string(" ") : std::string(rest.substr(0, fit)), MD_CODE, -1, 0, MD_CODE});
          out.push_back(std::move(line));
          rest.remove_prefix(fit);
          col += fit;
        } while (!rest.empty());
      }
      break;
    }
    case MdBlockKind::RULE: {
      proto.kind = MdLineKind::RULE;
      out.push_back(proto);
      break;
    }
    case MdBlockKind::IMAGE: {
      std::optional<MdImageExtent> size;
      if (image_size) size = image_size(block.src);
      if (size && size->w > 0 && size->h > 0) {
        // Shrunk to fit the width and the height limit, never enlarged.
        F32 scale = Math::Min(1.0f, Math::Min(avail / size->w, style.image_max_height / size->h));
        MdLine line = proto;
        line.kind = MdLineKind::IMAGE;
        line.image_w = size->w * scale;
        line.image_h = size->h * scale;
        line.image = std::move(size->id);
        std::string alt;
        int link = -1;
        for (const MdRun &run : block.runs) {
          alt += run.text;
          if (run.link >= 0) link = run.link;
        }
        std::replace(alt.begin(), alt.end(), '\n', ' ');
        line.segments.push_back({alt, MD_LINK, link, 0, MD_LINK});
        out.push_back(std::move(line));
      } else {
        // Not loaded (or no images here): its alt text, a link to it.
        MdFlow flow(out, measure, proto, avail);
        flow.Runs(block.runs, MD_PLAIN);
        flow.Finish();
      }
      break;
    }
    case MdBlockKind::TABLE: {
      size_t columns = 0;
      for (const auto &row : block.rows) columns = Math::Max(columns, row.size());
      std::vector<F32> col_w(columns, 0);
      for (size_t r = 0; r < block.rows.size(); r++) {
        for (size_t c = 0; c < block.rows[r].size(); c++) {
          col_w[c] = Math::Max(col_w[c], _MdCellWidth(block.rows[r][c], r == 0 ? MD_BOLD : MD_PLAIN, measure));
        }
      }
      F32 total = 0;
      for (F32 w : col_w) total += w;
      total += style.cell_padding * (columns > 0 ? columns - 1 : 0);

      if (total <= avail) {
        std::vector<F32> edges;
        F32 edge_x = 0;
        for (F32 w : col_w) {
          edges.push_back(edge_x);
          edge_x += w + style.cell_padding;
        }
        edges.push_back(total);
        for (size_t r = 0; r < block.rows.size(); r++) {
          MdLine line = proto;
          line.kind = MdLineKind::TABLE_ROW;
          line.header_row = r == 0;
          line.columns = edges;
          if (r > 0) line.gap_before = 2;
          F32 col_x = 0;
          for (size_t c = 0; c < block.rows[r].size(); c++) {
            F32 x = col_x;
            for (const MdRun &run : block.rows[r][c]) {
              U8 run_style = run.style | (r == 0 ? MD_BOLD : MD_PLAIN);
              std::string text = run.text;
              std::replace(text.begin(), text.end(), '\n', ' ');
              line.segments.push_back({text, run_style, run.link, x, run.style});
              x += measure(run_style, text);
            }
            col_x += col_w[c] + style.cell_padding;
          }
          out.push_back(std::move(line));
        }
      } else {
        // Too wide for columns: each row as "a | b | c", wrapped.
        for (size_t r = 0; r < block.rows.size(); r++) {
          std::vector<MdRun> runs;
          for (size_t c = 0; c < block.rows[r].size(); c++) {
            if (c > 0) runs.push_back({" | ", MD_PLAIN, -1});
            runs.insert(runs.end(), block.rows[r][c].begin(), block.rows[r][c].end());
          }
          MdLine row_proto = proto;
          if (r > 0) row_proto.gap_before = 2;
          MdFlow flow(out, measure, row_proto, avail);
          flow.Runs(runs, r == 0 ? MD_BOLD : MD_PLAIN);
          flow.Finish();
        }
      }
      break;
    }
    }
  }
  return out;
}

auto MdEscape(std::string_view text) -> std::string
{
  std::string out;
  out.reserve(text.size() + text.size() / 8);
  for (size_t i = 0; i < text.size(); i++) {
    char c = text[i];
    if (c == '\r') continue;
    if (c == '\n') {
      if (i + 1 < text.size()) out += "\\\n"; // a backslash before a line break: a hard break
      continue;
    }
    // Any ASCII punctuation may be backslash-escaped, so escape all of it.
    if ((unsigned char)c < 0x80 && std::ispunct((unsigned char)c)) out += '\\';
    out += c;
  }
  return out;
}

auto MdHeadingSlug(std::string_view text) -> std::string
{
  std::string slug;
  for (unsigned char c : text) {
    if (c >= 'A' && c <= 'Z') slug += (char)(c - 'A' + 'a');
    else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c >= 0x80) slug += (char)c;
    else if (c == ' ') slug += '-';
  }
  return slug;
}

auto MdFindHeading(const MdDoc &doc, std::string_view slug) -> int
{
  std::unordered_map<std::string, int> seen; // how many headings had each slug so far
  for (size_t b = 0; b < doc.blocks.size(); b++) {
    const MdBlock &block = doc.blocks[b];
    if (block.kind != MdBlockKind::HEADING) continue;
    std::string text;
    for (const MdRun &run : block.runs) text += run.text;
    std::string base = MdHeadingSlug(text);
    int n = seen[base]++;
    if ((n == 0 ? base : base + "-" + std::to_string(n)) == slug) return (int)b;
  }
  return -1;
}

auto MdFontId(U8 style) -> const char *
{
  if (style & MD_CODE) return "font.ui.code";
  switch (style & MD_HEADING_SIZE) {
  case MD_H1: return "font.ui.h1";
  case MD_H2: return "font.ui.h2";
  case MD_H3: return "font.ui.h3";
  }
  if (style & MD_BOLD) return "font.ui.bold";
  if (style & MD_ITALIC) return "font.ui.italic";
  return "font.ui";
}

static F32 _MdLineHeight(const MdLine &line, const MdLineHeights &heights)
{
  if (line.kind == MdLineKind::RULE) return heights.rule;
  if (line.kind == MdLineKind::CODE) return heights.code;
  if (line.kind == MdLineKind::IMAGE) return line.image_h;
  if (line.heading >= 1 && line.heading <= 3) return heights.heading[line.heading];
  return heights.text;
}

auto MdStackLines(const std::vector<MdLine> &lines, const MdLineHeights &heights) -> MdStack
{
  MdStack stack;
  stack.tops.reserve(lines.size());
  stack.heights.reserve(lines.size());
  F32 y = 0;
  for (const MdLine &line : lines) {
    F32 height = _MdLineHeight(line, heights);
    y += line.gap_before;
    stack.tops.push_back(y);
    stack.heights.push_back(height);
    y += height;
  }
  stack.total = y;
  return stack;
}
