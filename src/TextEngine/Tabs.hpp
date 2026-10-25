#pragma once

#include "Basics/Types.hpp"
#include <string>
#include <string_view>
#include <vector>

// Tabs stay '\t' in the buffer and are expanded only where text is drawn or
// measured. A tab reaches the next multiple of the tab width, counted in
// visual columns: characters as drawn, where one tab spans several. A line's
// stops are counted from its start. Characters are counted as Utf8 counts
// them.

// The visual column at which character `col` of `line` starts; the line's
// visual width when `col` is past its end.
auto TabsVisualColumn(std::string_view line, I32 col, I32 tab_width) -> I32;
// TabsVisualColumn of every character of `line` and of its end, in one pass:
// the result has the line's length + 1 entries.
auto TabsVisualColumns(std::string_view line, I32 tab_width) -> std::vector<I32>;
// The character of `line` whose visual span holds `vcol`; the line's length
// when `vcol` is past its end.
auto TabsColumnAtVisual(std::string_view line, I32 vcol, I32 tab_width) -> I32;
// `text` with each tab replaced by the spaces up to its stop, for `text`
// starting at visual column `start_vcol`. The result has no tabs, so any
// piece of it measures the same as on its own. With `col_starts`, also where
// each character of `text` starts in the result, plus the result's size.
auto TabsExpand(std::string_view text, I32 start_vcol, I32 tab_width,
                std::vector<UZ> *col_starts = nullptr) -> std::string;
