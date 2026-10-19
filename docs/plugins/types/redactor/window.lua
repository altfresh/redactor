---@meta
-- Type definitions for require("redactor.window"). Status bar, window state and prompts.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- Registers or updates a status bar item. Clicking it runs commandId.
---@param id string
---@param text string
---@param commandId? string
---@return boolean
function M.setStatusBarItem(id, text, commandId) end

--- Alias of setStatusBarItem with a command.
---@param id string
---@param text string
---@param commandId string
---@return boolean
function M.setStatusBarButton(id, text, commandId) end

--- Text of a status bar item, "" if absent.
---@param id string
---@return string
function M.getStatusBarItem(id) end

--- Removes a status bar item.
---@param id string
---@return boolean
function M.removeStatusBarItem(id) end

--- Width of the active window in pixels.
---@return integer
function M.getWidth() end

--- Height of the active window in pixels.
---@return integer
function M.getHeight() end

--- True if the active window has keyboard focus.
---@return boolean
function M.isFocused() end

--- Modal prompt with action buttons.
---@param title string
---@param message string
---@param actions table
---@param callback fun(action: string, label: string)
---@return boolean
function M.showActionPrompt(title, message, actions, callback) end

--- Fuzzy-searchable picker. callback(nil) on cancel.
---@param items table
---@param options? string|table
---@param callback fun(id?: string, label?: string)
---@return boolean
function M.showQuickPick(items, options, callback) end

return M
