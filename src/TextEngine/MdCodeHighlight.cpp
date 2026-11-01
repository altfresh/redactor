#include "MdCodeHighlight.hpp"
#include "Basics/Box.hpp"
#include "Basics/Utf8.hpp"
#include "Ext/Treesitter.hpp"
#include "TextEngine/Buffer.hpp"
#include <unordered_map>

// One parser per language, made the first time a code block has it.
static std::unordered_map<int, Box<TreeSitter>> s_md_highlighters;

auto MdHighlightCode(const HighlightScopes &hl, const std::string &lang, const std::vector<std::string> &lines)
  -> std::vector<std::vector<MdCodeRun>>
{
  TreeSitter::Language language = TreeSitter::FindLanguageForFence(lang);
  if (language == TreeSitter::Language::NONE) return {};
  Box<TreeSitter> &ts = s_md_highlighters[(int)language];
  if (!ts) ts = Box<TreeSitter>::Make(language);

  std::string text;
  for (size_t i = 0; i < lines.size(); i++) {
    text += lines[i];
    text += '\n';
  }
  Buffer buf;
  buf.Insert({0, 0}, text);
  ts->Reparse(hl, buf);

  std::vector<std::vector<MdCodeRun>> colors(lines.size());
  for (const TextLine &line : ts->GetSegments()) {
    for (const TextSeg &seg : line.segments) {
      size_t n = (size_t)seg.range.from.line;
      if (n >= colors.size() || seg.range.to.line != seg.range.from.line) continue;
      // Segment columns are characters; runs are bytes, as the laid-out lines' offsets are.
      colors[n].push_back({(U32)Utf8::ByteOfGlyph(lines[n], (UZ)seg.range.from.column),
                           (U32)Utf8::ByteOfGlyph(lines[n], (UZ)seg.range.to.column), seg.color});
    }
  }
  return colors;
}
