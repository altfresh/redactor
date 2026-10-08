#include "TreeSitterExtension.hpp"

// --- TreeSitterState ---

TreeSitterState::TreeSitterState(TreeSitter::Language lang)
  : ts(lang) {}

// --- TreeSitterExtension ---

TreeSitterExtension::TreeSitterExtension(TreeSitter::Language language)
  : lang(language) {}

auto TreeSitterExtension::CreateState(DocumentInfo &/*doc*/) -> std::unique_ptr<ExtensionState>
{
  return std::make_unique<TreeSitterState>(lang);
}

void TreeSitterExtension::OnBufferOpen(ExtensionState &state, DocumentInfo &doc)
{
  auto &s = static_cast<TreeSitterState &>(state);
  s.ts.Reparse(doc.hl, doc.buffer);
}

void TreeSitterExtension::OnBufferEdit(ExtensionState &state, DocumentInfo &doc, const TextEdit &edit)
{
  auto &s = static_cast<TreeSitterState &>(state);
  s.ts.Edit(doc.hl, doc.buffer, edit);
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
    registry.Register(info.extensions, std::make_unique<TreeSitterExtension>(info.language));
  }
}
