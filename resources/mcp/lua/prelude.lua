-- script_run's prelude (MCP_SERVER_PLAN.md N8): print, cmd, tool, progress and
-- wf over the host's bindings, which take plain values only -- whatever can run
-- Lua code (tostring, __index) runs here first. Then the sandbox's last word on
-- setmetatable, load, collectgarbage and require, and the seed.

local host, shapes, null, seed = ...

local rawsetmetatable, rawload, rawgc = setmetatable, load, collectgarbage
local type, tostring, tonumber, select, error, rawget = type, tostring, tonumber, select, error, rawget
local concat = table.concat
local env = _ENV

rawsetmetatable(null, {__tostring = function() return "wf.null" end, __name = "wf.null"})

-- cmd.<name>{...} runs a registry command and raises its error at the script's
-- line; cmd.try.<name>{...} answers ok and the result or the message instead.
local function caller(kind)
  return rawsetmetatable({}, {__index = function(_, name)
    return function(t)
      local ok, value = host.call(kind, name, t)
      if not ok then error(value, 2) end
      return value
    end
  end})
end

cmd = caller("cmd")
tool = caller("tool")
cmd.try = rawsetmetatable({}, {__index = function(_, name)
  return function(t)
    return host.call("cmd", name, t)
  end
end})

function print(...)
  local n = select("#", ...)
  local parts = {}
  for i = 1, n do
    parts[i] = tostring((select(i, ...)))
  end
  host.print(concat(parts, "\t"))
end

function progress(done, total, text)
  host.progress(tonumber(done) or 0, tonumber(total) or 0, text ~= nil and tostring(text) or "")
end

wf = {
  null = null,
  -- An empty table is an array or an object as the command's schema says;
  -- where it says neither, these decide.
  array = function(t)
    t = t or {}
    shapes[t] = "array"
    return t
  end,
  object = function(t)
    t = t or {}
    shapes[t] = "object"
    return t
  end,
  clock = host.clock,
}

-- An object is marked for finalization only by the setmetatable that gives it
-- a __gc, so refusing one here keeps every collector and lua_close free of Lua.
function setmetatable(t, mt)
  if type(mt) == "table" and rawget(mt, "__gc") ~= nil then
    error("setmetatable: __gc is not allowed in a script", 2)
  end
  return rawsetmetatable(t, mt)
end

-- Text only: no bytecode.
function load(chunk, name, mode, chunkenv)
  if type(chunk) ~= "string" then
    return nil, "load takes a string in a script"
  end
  return rawload(chunk, name, "t", chunkenv == nil and env or chunkenv)
end

function collectgarbage(opt, ...)
  opt = opt or "collect"
  if opt ~= "count" and opt ~= "collect" and opt ~= "step" then
    error("collectgarbage: a script may only count, collect or step", 2)
  end
  return rawgc(opt, ...)
end

-- The modules shipped beside this prelude, by name; never a path.
local loaded = {}
function require(name)
  if type(name) ~= "string" or not name:match("^[a-z_]+$") then
    error("require: only the shipped modules, by name (wf_math)", 2)
  end
  local mod = loaded[name]
  if mod ~= nil then
    return mod
  end
  local source, why = host.module(name)
  if not source then
    error("require: " .. why, 2)
  end
  local chunk, err = rawload(source, "=" .. name, "t", env)
  if not chunk then
    error(err, 2)
  end
  mod = chunk(name)
  if mod == nil then
    mod = true
  end
  loaded[name] = mod
  return mod
end

math.randomseed(seed)
wf.math = require("wf_math")
