---@meta
-- Type definitions for require("redactor.config"). Plugin settings from config.toml.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- Typed value, or default, or nil if absent.
---@param key string
---@param default? any
---@return any
function M.get(key, default) end

--- Sets a value, persists it, and triggers onConfigChanged.
---@param key string
---@param value string|boolean|number
function M.set(key, value) end

--- True if the key is defined.
---@param key string
---@return boolean
function M.has(key) end

return M
