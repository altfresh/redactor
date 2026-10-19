---@meta
-- Type definitions for require("redactor.editor"). The focused editor.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- The whole buffer.
---@return string
function M.getText() end

--- Number of lines.
---@return integer
function M.getLineCount() end

--- One line, without its line ending.
---@param line integer
---@return string
function M.getLine(line) end

--- Cursor line (0-based).
---@return integer
function M.getCursorLine() end

--- Cursor column (0-based).
---@return integer
function M.getCursorCol() end

--- Whether there is a selection.
---@return boolean
function M.hasSelection() end

--- The selected text, "" if none.
---@return string
function M.getSelectionText() end

--- Inserts text; false if it was a no-op.
---@param line integer
---@param col integer
---@param text string
---@return boolean
function M.insertText(line, col, text) end

--- Deletes a range; false if it was a no-op.
---@param fromLine integer
---@param fromCol integer
---@param toLine integer
---@param toCol integer
---@return boolean
function M.remove(fromLine, fromCol, toLine, toCol) end

--- Replaces the selection; false if there is none.
---@param text string
---@return boolean
function M.replaceSelection(text) end

--- Opens a file in a new editor tab (absolute path).
---@param path string
function M.openFile(path) end

--- Opens a new scratch buffer with content.
---@param content string
function M.newBuffer(content) end

--- Shows a unified diff in the diff viewer.
---@param title string
---@param patch string
function M.openDiff(title, patch) end

--- Shows CSV data in a table tab.
---@param title string
---@param csv string
---@return boolean
function M.openTable(title, csv) end

--- File path of the active buffer, "" if untitled.
---@return string
function M.getFilePath() end

--- Language identifier of the active buffer.
---@return string
function M.getLanguage() end

--- Whether the buffer has unsaved changes.
---@return boolean
function M.isDirty() end

--- Saves the active buffer to disk.
---@return boolean
function M.save() end

--- Sets the cursor and clears the selection.
---@param line integer
---@param col integer
---@return boolean
function M.setCursor(line, col) end

--- Sets the selection.
---@param fromLine integer
---@param fromCol integer
---@param toLine integer
---@param toCol integer
---@return boolean
function M.setSelection(fromLine, fromCol, toLine, toCol) end

return M
