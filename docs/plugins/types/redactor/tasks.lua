---@meta
-- Type definitions for require("redactor.tasks"). Background processes. Needs the "tasks" or "process" permission.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- True if the permission is granted.
---@return boolean
function M.permitted() end

--- Starts a process; returns a task id, or 0 on failure.
---@param command string
---@param args? string[]
---@param cwd? string
---@return integer
function M.spawn(command, args, cwd) end

--- Starts a process with a callback; returns the task id. Options: cwd, timeout_ms.
---@param command string
---@param args? string[]
---@param opts_or_cb? table|fun(exitCode: integer, output: string)
---@param callback? fun(exitCode: integer, output: string)
---@return integer
function M.execute(command, args, opts_or_cb, callback) end

--- Cancels a running task.
---@param taskId integer
---@return boolean
function M.cancel(taskId) end

--- True if the task is running.
---@param taskId integer
---@return boolean
function M.isRunning(taskId) end

return M
