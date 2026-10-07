#include "DiffVis.hpp"
#include "UI/Theme.hpp"
#include "TextEngine/Buffer.hpp"
#include "TextEngine/Diff.hpp"
#include "TextEngine/TextEngine.hpp"

auto DiffVisualize(DiffParsed &diff) -> std::pair<Buffer, std::vector<TextLine>>
{
  Buffer buf;
  BufferCurs cursor = {};

  std::vector<TextLine> lines;

  cursor = buf.Insert(cursor, diff.file_a);
  cursor = buf.Insert(cursor, " >> ");
  cursor = buf.Insert(cursor, diff.file_b);
  cursor = buf.Insert(cursor, "\n");

  UZ line=0;
  auto put = [&](TextLine::Style s){
    // GetLineRangeInside, not GetLineRange: a TextSeg is read as a same-line
    // column span (by callers like Minimap.cpp, which only look at
    // .column), and GetLineRange's "to" cursor is column 0 of the *next*
    // line — that reads as an empty span and gets skipped everywhere but
    // TxtDrawSeg (which calls Buffer::GetRange, multi-line-aware, so the
    // main editor view never showed this).
    auto lr = buf.GetLineRangeInside(line++);
    lines.push_back({.style=s, .segments={TextSeg{.range=lr, .color=Th(0xFFFFFFFF)}}});
  };

  put(TextLine::Style::FILE_HEADER);
  for (auto &hunk : diff.diff) {
    for (auto &line_item: hunk.lines) {
      cursor = buf.Insert(cursor, line_item.value);
      cursor = buf.Insert(cursor, "\n");
      if (line_item.kind == DiffLine::Kind::ADD) {
        put(TextLine::Style::ADDED);
      } else if (line_item.kind == DiffLine::Kind::REMOVE) {
        put(TextLine::Style::REMOVED);
      } else {
        put(TextLine::Style::DEFAULT);
      }
    }
  }

  while (lines.size() < buf.lines.size()) {
    auto lr = buf.GetLineRangeInside(line++);
    lines.push_back({.style=TextLine::Style::DEFAULT, .segments={TextSeg{.range=lr, .color=Th(0xFFFFFFFF)}}});
  }

  return {std::move(buf), lines};
}
auto DiffVisualizeRaw(std::string_view diff) -> std::pair<Buffer, std::vector<TextLine>>
{
  Buffer buf;
  BufferCurs cursor = {};
  std::vector<TextLine> lines;

  size_t start = 0;
  UZ line_idx = 0;
  while(start < diff.size()) {
    size_t end = diff.find('\n', start);
    if (end == std::string_view::npos) end = diff.size();
    std::string_view line_v = diff.substr(start, end - start);
    
    cursor = buf.Insert(cursor, line_v);
    cursor = buf.Insert(cursor, "\n");
    
    TextLine::Style style = TextLine::Style::DEFAULT;
    if (line_v.rfind("commit ", 0) == 0 || line_v.rfind("diff --git", 0) == 0 || line_v.rfind("+++ ", 0) == 0 || line_v.rfind("--- ", 0) == 0 || line_v.rfind("@@ ", 0) == 0) {
      style = TextLine::Style::FILE_HEADER;
    } else if (line_v.rfind("+", 0) == 0) {
      style = TextLine::Style::ADDED;
    } else if (line_v.rfind("-", 0) == 0) {
      style = TextLine::Style::REMOVED;
    }
    
    auto lr = buf.GetLineRangeInside(line_idx++);
    lines.push_back({.style=style, .segments={TextSeg{.range=lr, .color=Th(0xFFFFFFFF)}}});

    start = end + 1;
  }
  while (lines.size() < buf.lines.size()) {
    auto lr = buf.GetLineRangeInside(line_idx++);
    lines.push_back({.style=TextLine::Style::DEFAULT, .segments={TextSeg{.range=lr, .color=Th(0xFFFFFFFF)}}});
  }
  return {std::move(buf), lines};
}
