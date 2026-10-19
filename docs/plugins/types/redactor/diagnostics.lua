---@meta
-- Type definitions for require("redactor.diagnostics"). Diagnostics shown in the editor.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- Sets diagnostics for a file. Empty diags clears the collection.
---@param file string
---@param collectionId? string
---@param diags? table
---@return boolean
function M.set(file, collectionId, diags) end

--- Clears a file's diagnostics in a collection.
---@param file string
---@param collectionId? string
---@return boolean
function M.clear(file, collectionId) end

--- Clears all diagnostics in a collection, or all collections.
---@param collectionId? string
---@return boolean
function M.clearAll(collectionId) end

--- Diagnostics for a file.
---@param file string
---@param collectionId? string
---@return table
function M.get(file, collectionId) end

return M
