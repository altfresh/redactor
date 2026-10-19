---@meta
-- Type definitions for require("redactor.decorations"). Editor decorations: line backgrounds, gutter icons, end-of-line text and inlay hints.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- Always true.
---@return boolean
function M.permitted() end

--- Replaces all decorations in a collection for a file.
---@param filePath string
---@param collectionId? string
---@param decorationsList table
function M.set(filePath, collectionId, decorationsList) end

--- Clears a collection for a file, or all collections if omitted.
---@param filePath string
---@param collectionId? string
function M.clear(filePath, collectionId) end

--- Clears all decorations, or one collection across files.
---@param collectionId? string
function M.clearAll(collectionId) end

--- Decorations for a file and collection.
---@param filePath string
---@param collectionId? string
---@return table
function M.get(filePath, collectionId) end

--- All decorations for a file.
---@param filePath string
---@return table
function M.getAll(filePath) end

--- Background color on a line (1-based).
---@param filePath string
---@param collectionId? string
---@param line integer
---@param color integer|string
function M.setLineBackground(filePath, collectionId, line, color) end

--- Gutter glyph or text on a line.
---@param filePath string
---@param collectionId? string
---@param line integer
---@param icon string
---@param color? integer|string
function M.setGutterIcon(filePath, collectionId, line, icon, color) end

--- Virtual text at the end of a line.
---@param filePath string
---@param collectionId? string
---@param line integer
---@param text string
---@param color? integer|string
function M.setEolText(filePath, collectionId, line, text, color) end

--- Inline badge at a line and column.
---@param filePath string
---@param collectionId? string
---@param line integer
---@param column integer
---@param text string
---@param color? integer|string
---@param bg? integer|string
function M.setInlayHint(filePath, collectionId, line, column, text, color, bg) end

return M
