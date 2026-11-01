#pragma once

// The syntax colors of a markdown code block, from the tree-sitter grammar of
// its fence's language. Shared by the markdown drawn in the Agent panel and
// the editor's rendered preview.

#include "Basics/Types.hpp"
#include "Ext/HighlightScopes.hpp"
#include <string>
#include <vector>

// A colored run of one line of code: code-point columns in that line.
struct MdCodeRun
{
  U32 start, end;
  Rgba color;
};

// Per line of `lines` (the code as laid out, see MdCodeLines), its colored
// runs. Empty when Redactor doesn't know the language.
auto MdHighlightCode(const HighlightScopes &hl, const std::string &lang, const std::vector<std::string> &lines)
  -> std::vector<std::vector<MdCodeRun>>;
