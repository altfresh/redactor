---@meta
-- Type definitions for require("redactor.storage"). Per-plugin text storage.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- Text of <key>.txt, or default, or nil if absent.
---@param key string
---@param default? string
---@return string
function M.readText(key, default) end

--- Writes <key>.txt (max 1 MB).
---@param key string
---@param text string
---@return boolean
function M.writeText(key, text) end

--- Deletes <key>.txt.
---@param key string
---@return boolean
function M.deleteKey(key) end

--- True if <key>.txt exists.
---@param key string
---@return boolean
function M.hasKey(key) end

--- All stored key names, sorted.
---@return string[]
function M.listKeys() end

return M
