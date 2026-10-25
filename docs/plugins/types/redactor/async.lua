---@meta
-- Type definitions for require("redactor.async"). Coroutine helpers. Use with redactor.process.
-- Keep in step with docs/plugins/lua-api.md, which is the reference.

local M = {}

--- Runs fn as a coroutine. An error in fn is reported as a plugin error.
---@param fn fun(...: any)
---@param ... any
function M.run(fn, ...) end

--- Inside async.run only: waits for an operation and returns its results.
---@param op fun(resume: fun(...: any))
---@return any
function M.await(op) end

return M
