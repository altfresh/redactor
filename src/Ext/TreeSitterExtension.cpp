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

TreeSitterExtension::TreeSitterExtension(TreeSitter::Language lang, bool markdown)
  : lang(lang), markdown(markdown) {}

auto TreeSitterExtension::CreateState(DocumentInfo &doc) -> std::unique_ptr<ExtensionState>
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

auto TreeSitterExtension::GetHighlights(ExtensionState &state, DocumentInfo &doc) -> const std::vector<TextLine> &
{
  auto &s = static_cast<TreeSitterState &>(state);
  return s.ts.GetSegments();
}

// --- PlainTextExtension ---

auto PlainTextExtension::CreateState(DocumentInfo &doc) -> std::unique_ptr<ExtensionState>
{
  return std::make_unique<PlainTextState>();
}

auto PlainTextExtension::GetHighlights(ExtensionState &state, DocumentInfo &doc) -> const std::vector<TextLine> &
{
  auto &s = static_cast<PlainTextState &>(state);
  s.empty_lines.clear();
  s.empty_lines.resize(doc.buffer.line_count);
  return s.empty_lines;
}
