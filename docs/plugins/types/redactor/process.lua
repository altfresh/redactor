---@meta
-- Type definitions for require("redactor.process"). Operations for async.await.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- An operation that runs cmd. Resolves to exitCode, output; exitCode -1 if the process could not start.
---@param cmd string
---@param args? string[]
---@param opts? table
---@return fun(resume: fun(exitCode: integer, output: string))
function M.exec(cmd, args, opts) end

return M
