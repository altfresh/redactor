#include "DiffVis.hpp"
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
    auto lr = buf.GetLineRange(line++);
    lines.push_back({.style=s, .segments={TextSeg{.range=lr, .color=0xFFFFFFFF}}});
  };

  put(TextLine::Style::FILE);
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
    auto lr = buf.GetLineRange(line++);
    lines.push_back({.style=TextLine::Style::DEFAULT, .segments={TextSeg{.range=lr, .color=0xFFFFFFFF}}});
  }

  return {std::move(buf), lines};
}
auto DiffVisualizeRaw(std::string_view diff) -> std::pair<Buffer, std::vector<TextLine>>
{
  Buffer buf;
  BufferCurs cursor = {};
  std::vector<TextLine> lines;

  buf.Insert(cursor, diff);

  for (UZ i = 0; i < buf.lines.size(); i++) {
    std::string_view line_v = buf.lines[i].data;
    TextLine::Style style = TextLine::Style::DEFAULT;
    if (line_v.rfind("commit ", 0) == 0 || line_v.rfind("diff --git", 0) == 0 || line_v.rfind("+++ ", 0) == 0 || line_v.rfind("--- ", 0) == 0 || line_v.rfind("@@ ", 0) == 0) {
      style = TextLine::Style::FILE;
    } else if (line_v.rfind("+", 0) == 0) {
      style = TextLine::Style::ADDED;
    } else if (line_v.rfind("-", 0) == 0) {
      style = TextLine::Style::REMOVED;
    }
    
    auto lr = buf.GetLineRange(i);
    lines.push_back({.style=style, .segments={TextSeg{.range=lr, .color=0xFFFFFFFF}}});
  }

  return {std::move(buf), lines};
}
