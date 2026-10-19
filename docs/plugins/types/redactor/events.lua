---@meta
-- Type definitions for require("redactor.events"). Document and key events. Listener names are shown first; synonyms also work.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- Always true.
---@return boolean
function M.permitted() end

--- Called when a document is opened.
---@param callback fun(path: string)
---@return boolean
function M.onDidOpen(callback) end

--- Called when a document is modified.
---@param callback fun(path: string)
---@return boolean
function M.onDidChange(callback) end

--- Called when a document is saved.
---@param callback fun(path: string)
---@return boolean
function M.onDidSave(callback) end

--- Called when the active editor tab changes.
---@param callback fun(path: string)
---@return boolean
function M.onDidChangeActiveEditor(callback) end

--- Observe-only: called on each key press (not auto-repeat) with a name such as "ctrl+shift+p".
---@param callback fun(key: string)
---@return boolean
function M.onKey(callback) end

--- Alias of onDidOpen.
---@param callback fun(path: string)
---@return boolean
function M.on_buffer_open(callback) end

--- Alias of onDidChange.
---@param callback fun(path: string)
---@return boolean
function M.on_buffer_edit(callback) end

--- Alias of onDidSave.
---@param callback fun(path: string)
---@return boolean
function M.on_buffer_save(callback) end

--- The last dispatched event as { kind, kind_id, path }, or nil.
---@return table
function M.getLastEvent() end

--- Path of the last dispatched event.
---@return string
function M.getLastPath() end

--- Kind id of the last event: 1 open, 2 change, 3 save, 4 active.
---@return integer
function M.getLastKind() end

return M
