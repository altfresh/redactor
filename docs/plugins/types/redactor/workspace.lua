---@meta
-- Type definitions for require("redactor.workspace"). The project.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- Project root, "" if no project folder is open.
---@return string
function M.getRoot() end

--- Absolute path of the active file, "" if untitled.
---@return string
function M.getActiveFile() end

--- Paths open in editor tabs.
---@return string[]
function M.getOpenFiles() end

--- Relative paths matching a substring, capped at 500.
---@param pattern? string
---@return string[]
function M.findFiles(pattern) end

return M
