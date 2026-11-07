#include "test_common.hpp"
#include "UI/Markdown.hpp"
#include "Ext/Treesitter.hpp"
#include <cassert>
#include <string>

// Every character 10 wide (counting UTF-8 characters, not bytes).
static F32 _MdMeasure(U8 /*style*/, std::string_view text)
{
  F32 chars = 0;
  for (char c : text) chars += ((U8)c & 0xC0) != 0x80;
  return chars * 10;
}

static std::string _MdLineText(const MdLine &line)
{
  std::string text;
  for (const auto &seg : line.segments) text += seg.text;
  return text;
}

void test_markdown_parse()
{
  // Inline styles merge into runs; soft breaks are spaces.
  MdDoc doc = MdParse("Some **bold** and *it* and `code`\nsame paragraph.");
  assert(doc.blocks.size() == 1);
  const auto &runs = doc.blocks[0].runs;
  assert(runs.size() == 7);
  assert(runs[1].text == "bold" && runs[1].style == MD_BOLD);
  assert(runs[3].text == "it" && runs[3].style == MD_ITALIC);
  assert(runs[5].text == "code" && runs[5].style == MD_CODE && runs[5].link == -1);
  assert(runs[6].text == " same paragraph.");

  // Headings, rules, code blocks, quotes.
  doc = MdParse("# Title\n\n---\n\n```cpp\nint x;\n```\n\n> quoted\n");
  assert(doc.blocks.size() == 4);
  assert(doc.blocks[0].kind == MdBlockKind::HEADING && doc.blocks[0].heading == 1);
  assert(doc.blocks[1].kind == MdBlockKind::RULE);
  assert(doc.blocks[2].kind == MdBlockKind::CODE && doc.blocks[2].code == "int x;" && doc.blocks[2].lang == "cpp");
  assert(doc.blocks[3].quote == 1 && doc.blocks[3].runs[0].text == "quoted");

  // Lists: markers, nesting, numbering, tasks.
  doc = MdParse("- one\n- two\n  1. inner\n  2. next\n- [x] done\n");
  assert(doc.blocks.size() == 5);
  assert(doc.blocks[0].marker == "\xE2\x80\xA2" && doc.blocks[0].indent == 1 && doc.blocks[0].tight);
  assert(doc.blocks[2].marker == "1." && doc.blocks[2].indent == 2);
  assert(doc.blocks[3].marker == "2.");
  assert(doc.blocks[4].marker == "[x]" && doc.blocks[4].runs[0].text == "done");

  // Links, and inline code that names a file.
  doc = MdParse("See [docs](https://example.com) and `src/main.cpp:12`, not `x = 1`.");
  assert(doc.links.size() == 2);
  assert(doc.links[0] == "https://example.com");
  assert(doc.links[1] == "src/main.cpp:12");
  assert(doc.blocks[0].runs[1].style == MD_LINK && doc.blocks[0].runs[1].link == 0);

  // Tables, with entities decoded.
  doc = MdParse("| a | b |\n|---|---|\n| 1 &amp; 2 | 3 |\n");
  assert(doc.blocks.size() == 1 && doc.blocks[0].kind == MdBlockKind::TABLE);
  assert(doc.blocks[0].rows.size() == 2 && doc.blocks[0].rows[1][0][0].text == "1 & 2");

  // Paths.
  assert(MdLooksLikePath("src/UI/Markdown.cpp"));
  assert(MdLooksLikePath("main.cpp:12:4"));
  assert(MdLooksLikePath("README.md#L5"));
  assert(!MdLooksLikePath("std::string"));
  assert(!MdLooksLikePath("foo()"));
  assert(!MdLooksLikePath("https://example.com/a.html"));
  assert(!MdLooksLikePath("make test"));
}

void test_markdown_layout()
{
  // Wrapping at spaces, styles kept per segment, x positions in order.
  MdDoc doc = MdParse("aaa **bbb** ccc ddd");
  auto lines = MdLayoutDoc(doc, 100, _MdMeasure); // 10 characters a line
  assert(lines.size() == 2);
  assert(_MdLineText(lines[0]) == "aaa bbb ");
  assert(lines[0].segments[1].style == MD_BOLD && lines[0].segments[1].x == 40);
  assert(_MdLineText(lines[1]) == "ccc ddd");

  // A word longer than a line is split.
  lines = MdLayoutDoc(MdParse("abcdefghijklmnop"), 100, _MdMeasure);
  assert(lines.size() == 2 && _MdLineText(lines[0]) == "abcdefghij" && _MdLineText(lines[1]) == "klmnop");

  // List markers hang: wrapped lines start under the text, not the marker.
  lines = MdLayoutDoc(MdParse("- aaa bbb ccc"), 120, _MdMeasure);
  assert(lines.size() == 2);
  assert(lines[0].indent == 18 && lines[0].segments[0].text == "\xE2\x80\xA2");
  assert(lines[0].segments[1].x == 30); // "•" plus two spaces
  assert(lines[1].segments[0].x == 30);

  // Code blocks: one line per source line, long lines split, never re-flowed.
  lines = MdLayoutDoc(MdParse("```\nshort\n\nabcdefghijklmnopqrstuvwxyz\n```"), 100, _MdMeasure);
  assert(lines.size() == 6);
  for (const auto &line : lines) assert(line.kind == MdLineKind::CODE);
  assert(_MdLineText(lines[0]) == "short" && _MdLineText(lines[1]) == " ");
  assert(_MdLineText(lines[2]) == "abcdefgh"); // 100 - 2 * 8 padding fits 8
  assert(lines[0].gap_before == 0 && lines[1].gap_before == 0);

  // Tables in columns when they fit, as "a | b" lines when they don't.
  lines = MdLayoutDoc(MdParse("| a | bb |\n|---|---|\n| ccc | d |\n"), 200, _MdMeasure);
  assert(lines.size() == 2 && lines[0].kind == MdLineKind::TABLE_ROW && lines[0].header_row);
  assert(lines[1].segments[1].x == 30 + 16); // after the widest cell of column 1, plus padding
  assert(lines[0].columns == std::vector<F32>({0, 30 + 16, 30 + 20 + 16}) && lines[1].columns == lines[0].columns);
  lines = MdLayoutDoc(MdParse("| a | bb |\n|---|---|\n| ccc | d |\n"), 40, _MdMeasure);
  assert(lines[0].kind == MdLineKind::TEXT);

  // Gaps between blocks, small ones between items of a tight list.
  lines = MdLayoutDoc(MdParse("para\n\n- one\n- two\n"), 200, _MdMeasure);
  assert(lines.size() == 3);
  assert(lines[0].gap_before == 0 && lines[1].gap_before == 8 && lines[2].gap_before == 2);

  // Hard breaks.
  lines = MdLayoutDoc(MdParse("one  \ntwo"), 200, _MdMeasure);
  assert(lines.size() == 2 && _MdLineText(lines[1]) == "two");

  // Headings: bold, H1-H3 sized (inline code in one keeps the size bits),
  // H4 just bold; H1-H3 stand further from the text before them.
  lines = MdLayoutDoc(MdParse("# One `x`\n\n## Two\n\n### Three\n\n#### Four\n\ntext"), 400, _MdMeasure);
  assert(lines.size() == 5);
  assert(lines[0].heading == 1 && lines[0].segments[0].style == (MD_BOLD | MD_H1));
  assert((lines[0].segments.back().style & (MD_CODE | MD_HEADING_SIZE)) == (MD_CODE | MD_H1));
  assert(lines[1].segments[0].style == (MD_BOLD | MD_H2) && lines[1].gap_before == 16);
  assert(lines[2].segments[0].style == (MD_BOLD | MD_H3) && lines[2].gap_before == 16);
  assert(lines[3].segments[0].style == MD_BOLD && lines[3].gap_before == 8);
  assert(lines[4].segments[0].style == MD_PLAIN && lines[4].heading == 0);
}

void test_markdown_wraps()
{
  // A word-wrapped line continues the one before it; a line break in the text
  // is a wrap too, marked as a hard break. A block's first line continues nothing.
  auto lines = MdLayoutDoc(MdParse("aaa bbb ccc ddd"), 100, _MdMeasure); // 10 characters a line
  assert(lines.size() == 2 && !lines[0].wrapped && lines[1].wrapped && !lines[1].hard_break);

  lines = MdLayoutDoc(MdParse("one  \ntwo"), 200, _MdMeasure);
  assert(lines.size() == 2 && lines[1].wrapped && lines[1].hard_break);

  lines = MdLayoutDoc(MdParse("para\n\nnext"), 200, _MdMeasure);
  assert(lines.size() == 2 && !lines[1].wrapped);
}

void test_markdown_source_lines()
{
  // A block takes the line of its first text. A tight item's text makes its
  // block late, and it still gets its own line. A code block's is its first
  // line (below the fence); a rule has none.
  MdDoc doc = MdParse("# Head\n\npara one\nstill para\n\n- item\n- item two\n\n```\ncode\n```\n\n---\n\nend");
  assert(doc.blocks.size() == 7);
  assert(doc.blocks[0].source_line == 0);
  assert(doc.blocks[1].source_line == 2);
  assert(doc.blocks[2].source_line == 5);
  assert(doc.blocks[3].source_line == 6);
  assert(doc.blocks[4].source_line == 9);
  assert(doc.blocks[5].source_line == -1);
  assert(doc.blocks[6].source_line == 14);
}

void test_markdown_stack()
{
  // Stacked by their heights and gaps: a line's text starts after its gap.
  // The gaps are those of test_markdown_layout's list: 0, 8, 2.
  auto lines = MdLayoutDoc(MdParse("para\n\n- one\n- two\n"), 200, _MdMeasure);
  MdLineHeights heights; // text 16
  MdStack stack = MdStackLines(lines, heights);
  assert(stack.tops.size() == 3 && stack.heights.size() == 3);
  assert(stack.tops[0] == 0 && stack.tops[1] == 16 + 8 && stack.tops[2] == 16 + 8 + 16 + 2);
  assert(stack.heights[0] == 16 && stack.heights[2] == 16);
  assert(stack.total == 16 + 8 + 16 + 2 + 16);

  // Headings and code take their own heights.
  heights.heading[1] = 30;
  heights.code = 20;
  lines = MdLayoutDoc(MdParse("# Hi\n\n```\nx\n```"), 200, _MdMeasure);
  stack = MdStackLines(lines, heights);
  assert(lines.size() == 2 && lines[0].heading == 1 && lines[1].kind == MdLineKind::CODE);
  assert(stack.heights[0] == 30 && stack.heights[1] == 20);
  assert(stack.tops[1] == 30 + lines[1].gap_before);
  assert(stack.total == 30 + lines[1].gap_before + 20);
}

void test_markdown_code_origin()
{
  // Code lines know their block, line and column, wrapped pieces included.
  MdDoc doc = MdParse("text\n\n```py\nab\tcd\nabcdefghijklmnop\n```");
  auto lines = MdLayoutDoc(doc, 100, _MdMeasure); // code fits 8 characters a line
  assert(lines.size() == 1 + 1 + 2);
  assert(lines[1].code_block == 1 && lines[1].code_line == 0 && lines[1].code_col == 0);
  assert(lines[2].code_line == 1 && lines[2].code_col == 0);
  assert(lines[3].code_line == 1 && lines[3].code_col == 8);
  assert(lines[0].code_block == -1);
  auto code = MdCodeLines("ab\tcd\r\nx");
  assert(code.size() == 2 && code[0] == "ab    cd" && code[1] == "x");
}

void test_markdown_fence_language()
{
  using L = TreeSitter::Language;
  assert(TreeSitter::FindLanguageForFence("cpp") == L::CPP);
  assert(TreeSitter::FindLanguageForFence("C++") == L::CPP);
  assert(TreeSitter::FindLanguageForFence("h") == L::CPP);
  assert(TreeSitter::FindLanguageForFence("py") == L::PYTHON);
  assert(TreeSitter::FindLanguageForFence("python3") == L::PYTHON);
  assert(TreeSitter::FindLanguageForFence("python title=a.py") == L::PYTHON);
  assert(TreeSitter::FindLanguageForFence("javascript") == L::JSTS);
  assert(TreeSitter::FindLanguageForFence("tsx") == L::JSTS);
  assert(TreeSitter::FindLanguageForFence("json") == L::JSON);
  assert(TreeSitter::FindLanguageForFence("bash") == L::BASH);
  assert(TreeSitter::FindLanguageForFence("haskell") == L::NONE);
  assert(TreeSitter::FindLanguageForFence("") == L::NONE);
  assert(TreeSitter::FindLanguageForFence("markdown-inline") == L::NONE);
}

// Plain text escaped reads back as itself: no styles, links or blocks, with
// its line breaks.
void test_markdown_escape()
{
  std::string plain = "# not a heading *nor* _this_ [x](y) `z` <b> 1. item\n- dash \\ end";
  MdDoc doc = MdParse(MdEscape(plain));
  assert(doc.blocks.size() == 1 && doc.blocks[0].kind == MdBlockKind::PARAGRAPH);
  std::string text;
  for (const MdRun &run : doc.blocks[0].runs) {
    assert(run.style == MD_PLAIN && run.link < 0);
    text += run.text;
  }
  assert(text == plain);
  assert(MdEscape("trailing\n") == "trailing"); // no break after the last line
}

// "#section" links: GitHub's slugs, repeated headings numbered, and the
// laid-out lines know their block, to find the heading's line.
void test_markdown_heading_anchors()
{
  assert(MdHeadingSlug("Languages inside languages") == "languages-inside-languages");
  assert(MdHeadingSlug("How it works?") == "how-it-works");
  assert(MdHeadingSlug("C / C++ & `code`") == "c--c--code");
  assert(MdHeadingSlug("snake_case-and-dash") == "snake_case-and-dash");

  MdDoc doc = MdParse("# Tree Sitter Pack\n\ntext\n\n## Usage\n\nmore\n\n## Usage\n\nagain\n\n### How *it* works");
  assert(MdFindHeading(doc, "tree-sitter-pack") == 0);
  assert(MdFindHeading(doc, "usage") == 2);
  assert(MdFindHeading(doc, "usage-1") == 4);
  assert(MdFindHeading(doc, "how-it-works") == 6);
  assert(MdFindHeading(doc, "missing") == -1);
  assert(MdFindHeading(doc, "text") == -1); // a paragraph, not a heading

  auto lines = MdLayoutDoc(doc, 400, _MdMeasure);
  assert(lines.size() == 7);
  for (size_t l = 0; l < lines.size(); l++) assert(lines[l].block == (int)l);
}

// A paragraph that is one image and nothing else is an image block: its alt
// text as runs (the source when there's none), linked to the image. An image
// beside text, inside a link (a badge), several in one paragraph, or on a
// list item's marker line stays inline, as a link.
void test_markdown_image_blocks()
{
  MdDoc doc = MdParse("![The *arch*](docs/arch.png \"t\")\n\n![](a.png)\n");
  assert(doc.blocks.size() == 2);
  const MdBlock &arch = doc.blocks[0];
  assert(arch.kind == MdBlockKind::IMAGE && arch.src == "docs/arch.png" && arch.source_line == 0);
  std::string alt;
  for (const MdRun &run : arch.runs) {
    alt += run.text;
    assert(run.link >= 0 && doc.links[run.link] == "docs/arch.png");
  }
  assert(alt == "The arch");
  assert(doc.blocks[1].kind == MdBlockKind::IMAGE && doc.blocks[1].src == "a.png");
  assert(doc.blocks[1].runs.size() == 1 && doc.blocks[1].runs[0].text == "a.png" &&
         doc.blocks[1].runs[0].style == MD_LINK);

  const char *inline_cases[] = {
    "See ![x](x.png)",
    "![x](x.png) after",
    "[![badge](b.svg)](https://ci)",
    "![a](a.png) ![b](b.png)",
    "**![x](x.png)**",
    "- ![x](x.png)",
  };
  for (const char *text : inline_cases) {
    doc = MdParse(text);
    for (const MdBlock &block : doc.blocks) assert(block.kind == MdBlockKind::PARAGRAPH);
  }

  // A later paragraph of a list item has no marker: it can be an image.
  doc = MdParse("- item\n\n  ![x](x.png)\n");
  assert(doc.blocks.size() == 2 && doc.blocks[1].kind == MdBlockKind::IMAGE && doc.blocks[1].indent == 1);
  // Text after it still parses as before.
  doc = MdParse("![x](x.png)\n\nnext *one*");
  assert(doc.blocks.size() == 2 && doc.blocks[1].kind == MdBlockKind::PARAGRAPH && doc.blocks[1].runs.size() == 2);
}

// An image block whose size is known is one IMAGE line, shrunk to the width
// and the height limit (never enlarged), stacked at its height; unknown, or
// with no size callback, it's its alt text as a link, as before.
void test_markdown_image_layout()
{
  MdDoc doc = MdParse("intro\n\n![big](big.png)\n\n![small](small.png)\n\n![tall](tall.png)\n\n![gone](gone.png)\n");
  MdImageSize sizes = [](std::string_view src) -> std::optional<MdImageExtent> {
    if (src == "big.png") return MdImageExtent{800, 200, {}};
    if (src == "small.png") return MdImageExtent{50, 20, {}};
    if (src == "tall.png") return MdImageExtent{100, 1000, {}};
    return std::nullopt;
  };
  MdLayoutStyle style;
  auto lines = MdLayoutDoc(doc, 400, _MdMeasure, style, sizes);
  assert(lines.size() == 5);

  assert(lines[1].kind == MdLineKind::IMAGE && lines[1].block == 1);
  assert(lines[1].image_w == 400 && lines[1].image_h == 100);
  assert(_MdLineText(lines[1]) == "big" && lines[1].segments[0].link >= 0);
  assert(doc.links[lines[1].segments[0].link] == "big.png");
  assert(lines[2].image_w == 50 && lines[2].image_h == 20);
  assert(lines[3].image_h == style.image_max_height && lines[3].image_w == 40);

  assert(lines[4].kind == MdLineKind::TEXT && _MdLineText(lines[4]) == "gone");
  assert(lines[4].segments[0].style & MD_LINK);

  MdLineHeights heights;
  heights.text = 16;
  MdStack stack = MdStackLines(lines, heights);
  assert(stack.heights[1] == 100 && stack.heights[2] == 20 && stack.heights[4] == 16);
  assert(stack.tops[2] == stack.tops[1] + 100 + lines[2].gap_before);

  // In a list: the indent comes off the width it's fitted to.
  doc = MdParse("- item\n\n  ![big](big.png)\n");
  lines = MdLayoutDoc(doc, 400, _MdMeasure, style, sizes);
  assert(lines.back().kind == MdLineKind::IMAGE && lines.back().indent == style.indent_step);
  assert(lines.back().image_w == 400 - style.indent_step);

  // No callback: every image is its alt text.
  lines = MdLayoutDoc(MdParse("![big](big.png)"), 400, _MdMeasure);
  assert(lines.size() == 1 && lines[0].kind == MdLineKind::TEXT && _MdLineText(lines[0]) == "big");
}

REGISTER_TEST(test_markdown_image_blocks);
REGISTER_TEST(test_markdown_image_layout);
REGISTER_TEST(test_markdown_escape);
REGISTER_TEST(test_markdown_parse);
REGISTER_TEST(test_markdown_fence_language);
REGISTER_TEST(test_markdown_code_origin);
REGISTER_TEST(test_markdown_layout);
REGISTER_TEST(test_markdown_stack);
REGISTER_TEST(test_markdown_source_lines);
REGISTER_TEST(test_markdown_wraps);
REGISTER_TEST(test_markdown_heading_anchors);
