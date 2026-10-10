#include "TextEngine/Tabs.hpp"
#include "Basics/Utf8.hpp"

// How many visual columns a tab at `vcol` spans.
static auto _TabsSpan(I32 vcol, I32 tab_width) -> I32
{
  if (tab_width < 1) tab_width = 1;
  return tab_width - vcol % tab_width;
}

// Bytes of the character at `i`.
static auto _TabsCharBytes(std::string_view s, UZ i) -> UZ
{
  return s[i] == '\t' ? 1 : Utf8::GlyphLengthIn(s.data() + i, s.size() - i);
}

auto TabsVisualColumn(std::string_view line, I32 col, I32 tab_width) -> I32
{
  I32 vcol = 0;
  UZ i = 0;
  for (I32 c = 0; c < col && i < line.size(); c++) {
    vcol += line[i] == '\t' ? _TabsSpan(vcol, tab_width) : 1;
    i += _TabsCharBytes(line, i);
  }
  return vcol;
}

auto TabsVisualColumns(std::string_view line, I32 tab_width) -> std::vector<I32>
{
  std::vector<I32> vcols;
  I32 vcol = 0;
  UZ i = 0;
  while (i < line.size()) {
    vcols.push_back(vcol);
    vcol += line[i] == '\t' ? _TabsSpan(vcol, tab_width) : 1;
    i += _TabsCharBytes(line, i);
  }
  vcols.push_back(vcol);
  return vcols;
}

auto TabsColumnAtVisual(std::string_view line, I32 vcol, I32 tab_width) -> I32
{
  I32 at = 0;
  I32 c = 0;
  UZ i = 0;
  while (i < line.size()) {
    I32 span = line[i] == '\t' ? _TabsSpan(at, tab_width) : 1;
    if (vcol < at + span) return c;
    at += span;
    c++;
    i += _TabsCharBytes(line, i);
  }
  return c;
}

auto TabsExpand(std::string_view text, I32 start_vcol, I32 tab_width, std::vector<UZ> *col_starts) -> std::string
{
  if (col_starts) col_starts->clear();
  if (!col_starts && text.find('\t') == std::string_view::npos) return std::string(text);

  std::string out;
  out.reserve(text.size());
  I32 vcol = start_vcol;
  UZ i = 0;
  while (i < text.size()) {
    if (col_starts) col_starts->push_back(out.size());
    if (text[i] == '\t') {
      I32 span = _TabsSpan(vcol, tab_width);
      out.append((UZ)span, ' ');
      vcol += span;
      i++;
    } else {
      UZ n = _TabsCharBytes(text, i);
      out.append(text.data() + i, n);
      vcol++;
      i += n;
    }
  }
  if (col_starts) col_starts->push_back(out.size());
  return out;
}
