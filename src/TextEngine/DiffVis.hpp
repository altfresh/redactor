#pragma once
#include "Diff.hpp"
#include "TextEngine/TextEngine.hpp"

auto DiffVisualize(DiffParsed &diff) -> std::pair<Buffer, std::vector<TextLine>>;
auto DiffVisualizeRaw(std::string_view diff) -> std::pair<Buffer, std::vector<TextLine>>;

