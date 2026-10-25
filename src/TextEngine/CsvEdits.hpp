/* table actions as text edits: none of them touches the buffer */
#pragma once

#include "LSP/LspClient.hpp"
#include "TextEngine/CsvIndex.hpp"
#include <string>
#include <string_view>
#include <vector>

// Above this many rows an action is one replacement of the rows it spans,
// not an edit per row.
constexpr I32 CSV_BULK_ROWS = 10000;

struct CsvBlock { I32 row0, col0, row1, col1; };  // inclusive

auto CsvSetCell(CsvIndex &index, const Buffer &buffer, I32 row, I32 col, std::string_view value) -> std::vector<LspTextEdit>;
auto CsvClearCells(CsvIndex &index, const Buffer &buffer, CsvBlock block) -> std::vector<LspTextEdit>;
// Writes values from (row, col) on, adding rows and cells where needed.
auto CsvPasteBlock(CsvIndex &index, const Buffer &buffer, I32 row, I32 col,
                   const std::vector<std::vector<std::string>> &values) -> std::vector<LspTextEdit>;
// Clipboard text as rows of values: tab-separated if it has a tab, else in
// the file's delimiter. A final line break doesn't add a row.
auto CsvParseClipboard(std::string_view text, char file_delimiter) -> std::vector<std::vector<std::string>>;

// Rows of empty cells (as many as the widest row) before row `at`; at the
// row count, after the last.
auto CsvInsertRows(CsvIndex &index, const Buffer &buffer, I32 at, I32 count) -> std::vector<LspTextEdit>;
auto CsvDeleteRows(CsvIndex &index, const Buffer &buffer, I32 first, I32 count) -> std::vector<LspTextEdit>;
// Empty cells at `at` in every row that reaches it.
auto CsvInsertColumns(CsvIndex &index, const Buffer &buffer, I32 at, I32 count) -> std::vector<LspTextEdit>;
auto CsvDeleteColumns(CsvIndex &index, const Buffer &buffer, I32 first, I32 count) -> std::vector<LspTextEdit>;
// Rows [first, first+count) to just before row `before` (0..row count); nothing
// when `before` is inside the block or right after it.
auto CsvMoveRows(CsvIndex &index, const Buffer &buffer, I32 first, I32 count, I32 before) -> std::vector<LspTextEdit>;
