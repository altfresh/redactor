---@meta
-- Type definitions for require("redactor.commands"). Commands and toasts.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- Writes to the Redactor log.
---@param title string
---@param message string
function M.logMessage(title, message) end

--- Shows an info toast.
---@param title string
---@param message string
function M.notifyInfo(title, message) end

--- Shows a warning toast.
---@param title string
---@param message string
function M.notifyWarning(title, message) end

--- Shows an error toast.
---@param title string
---@param message string
function M.notifyError(title, message) end

return M
