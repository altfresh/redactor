#include "TreeSitterExtension.hpp"

// --- TreeSitterState ---

TreeSitterState::TreeSitterState(TreeSitter::Language lang, bool markdown)
  : ts(lang), is_markdown(markdown)
{
  if (markdown) {
    ts_inline = new TreeSitter(TreeSitter::Language::MARKDOWN_INLINE);
  }
}

TreeSitterState::~TreeSitterState()
{
  delete ts_inline;
}

// --- TreeSitterExtension ---

TreeSitterExtension::TreeSitterExtension(TreeSitter::Language language, bool is_markdown)
  : lang(language), markdown(is_markdown) {}

auto TreeSitterExtension::CreateState(DocumentInfo &/*doc*/) -> std::unique_ptr<ExtensionState>
{
  return std::make_unique<TreeSitterState>(lang, markdown);
}

void TreeSitterExtension::OnBufferOpen(ExtensionState &state, DocumentInfo &doc)
{
  auto &s = static_cast<TreeSitterState &>(state);
  s.ts.Reparse(doc.hl, doc.buffer);
  if (s.is_markdown && s.ts_inline) {
    s.ts.MergeInlineHighlights(doc.hl, doc.buffer, *s.ts_inline);
  }
}

void TreeSitterExtension::OnBufferEdit(ExtensionState &state, DocumentInfo &doc, const TextEdit &edit)
{
  auto &s = static_cast<TreeSitterState &>(state);
  s.ts.Edit(doc.hl, doc.buffer, edit);
  if (s.is_markdown && s.ts_inline) {
    s.ts.MergeInlineHighlights(doc.hl, doc.buffer, *s.ts_inline);
  }
}

auto TreeSitterExtension::GetHighlights(ExtensionState &state, DocumentInfo &/*doc*/) -> const std::vector<TextLine> &
{
  auto &s = static_cast<TreeSitterState &>(state);
  return s.ts.GetSegments();
}

void RegisterTreeSitterExtensions(ExtensionRegistry &registry)
{
  for (const TreeSitter::LanguageInfo &info : TreeSitter::Languages()) {
    if (info.extensions.empty()) continue;
    registry.Register(info.extensions,
        std::make_unique<TreeSitterExtension>(info.language, info.language == TreeSitter::Language::MARKDOWN));
  }
}

// --- PlainTextExtension ---

auto PlainTextExtension::CreateState(DocumentInfo &/*doc*/) -> std::unique_ptr<ExtensionState>
{
  return std::make_unique<PlainTextState>();
}

auto PlainTextExtension::GetHighlights(ExtensionState &state, DocumentInfo &doc) -> const std::vector<TextLine> &
{
  auto &s = static_cast<PlainTextState &>(state);
  Rgba default_color = doc.hl.GetOr(doc.hl.Map("ui.text"), {0xCCCCCCFF}).color;

  s.empty_lines.clear();
  s.empty_lines.reserve(doc.buffer.lines.size());
  for (IZ i = 0; i < (IZ)doc.buffer.lines.size(); i++) {
    TextLine line{};
    int len = doc.buffer.LineLength(i);
    if (len > 0) {
      line.segments.push_back(TextSeg{
        .range = {{(int)i, 0}, {(int)i, len}},
        .color = default_color,
      });
    }
    s.empty_lines.push_back(std::move(line));
  }
  return s.empty_lines;
}
