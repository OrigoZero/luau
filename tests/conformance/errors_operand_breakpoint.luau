-- This file is part of the Luau programming language and is licensed under MIT License; see LICENSE.txt for details
-- A breakpoint on a jump leaves the value a branch may have skipped unnamed
print("testing errors that name their operand with a breakpoint set")

local t = {}

local function pick(c)
  local v = t.first
  if c then
    v = t.second
  end
  return v.x
end

breakpoint(9)

local ok, err = pcall(pick, false)
assert(not ok)
err = err:sub((err:find(": ") or -1) + 2, #err)
assert(err == "attempt to index nil with 'x'", err)

return('OK')
