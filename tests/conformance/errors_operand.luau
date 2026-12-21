-- This file is part of the Luau programming language and is licensed under MIT License; see LICENSE.txt for details
-- A run-time error on a value of the wrong type names the expression the value came from
print("testing errors that name their operand")

local function ecall(fn, ...)
  local ok, err = pcall(fn, ...)
  assert(not ok)
  return err:sub((err:find(": ") or -1) + 2, #err)
end

local function check(got, expected)
  if got ~= expected then
    error(string.format("expected %q, got %q", expected, got), 2)
  end
end

-- index: locals, upvalues, globals and fields
local t = { a = {} }
check(ecall(function() return t.a.b.c end), "attempt to index nil with 'c' (field 't.a.b')")
check(ecall(function(x) return x.foo end, nil), "attempt to index nil with 'foo' (local 'x')")
check(ecall(function() return t.nope.x end), "attempt to index nil with 'x' (field 't.nope')")
check(ecall(function() return NoSuchGlobal.new(1) end), "attempt to index nil with 'new' (global 'NoSuchGlobal')")
check(ecall(function() return NoSuchGlobal.inner.deep end), "attempt to index nil with 'inner' (global 'NoSuchGlobal')")
check(ecall(function() return math.nope.deep end), "attempt to index nil with 'deep' (field 'math.nope')")
check(ecall(function(f) return f.x end, print), "attempt to index function with 'x' (local 'f')")
check(ecall(function(v) v.a.b = 1 end, {}), "attempt to index nil with 'b' (field 'v.a')")
check(ecall(function(v) return v[1].x end, {}), "attempt to index nil with 'x' (field 'v[1]')")
check(ecall(function(v, k) return v[k].x end, {}, "key"), "attempt to index nil with 'x' (field 'v[k]')")

-- the value a call returned
local lib = { none = function() return nil end }
check(ecall(function() return lib.none().x end), "attempt to index nil with 'x' (value returned by 'lib.none(...)')")
check(ecall(function() return t.a:nothing() end), "attempt to call missing method 'nothing' of table (field 't.a')")
check(ecall(function(v) return v:get().x end, { get = lib.none }), "attempt to index nil with 'x' (value returned by 'v:get(...)')")

-- call
check(ecall(function() return t.a.get(1) end), "attempt to call a nil value (field 't.a.get')")
check(ecall(function() return NoSuchFunction(1) end), "attempt to call a nil value (global 'NoSuchFunction')")
check(ecall(function(f) return f() end, nil), "attempt to call a nil value (local 'f')")
check(ecall(function(f) return f() end, 42), "attempt to call a number value (local 'f')")
check(ecall(function() return t.a() end), "attempt to call a table value (field 't.a')")

-- arithmetic, concatenation, comparison, length and iteration
check(ecall(function(x) return x + 1 end, nil), "attempt to perform arithmetic (add) on nil and number (local 'x')")
check(ecall(function(x) return 1 - t.n end, nil), "attempt to perform arithmetic (sub) on number and nil (field 't.n')")
check(ecall(function(x) return -x end, {}), "attempt to perform arithmetic (unm) on table (local 'x')")
check(ecall(function(x) return "a" .. x end, nil), "attempt to concatenate string with nil (local 'x')")
check(ecall(function(x) return x .. "a" .. "b" end, nil), "attempt to concatenate nil with string (local 'x')")
check(ecall(function(x) return x < 1 end, nil), "attempt to compare nil < number (local 'x')")
check(ecall(function(i) return i <= 8 end, "key"), "attempt to compare string <= number (local 'i')")
check(ecall(function(i) return 8 < i end, "key"), "attempt to compare number < string (local 'i')")
check(ecall(function(a, b) return a < b end, {}, "s"), "attempt to compare table < string (local 'a')")
check(ecall(function(x) return #x end, nil), "attempt to get length of a nil value (local 'x')")
check(ecall(function(x) for _ in x do end end, nil), "attempt to iterate over a nil value (local 'x')")

-- of the two operands of a binary operation, the one the operation cannot take is named
local v3 = vector.create(1, 2, 3)
check(ecall(function(p, o) return p + o end, v3, nil), "attempt to perform arithmetic (add) on vector and nil (local 'o')")
check(ecall(function(p, o) return p * o.speed end, v3, {}), "attempt to perform arithmetic (mul) on vector and nil (field 'o.speed')")
check(ecall(function(s, o) return s + o.n end, "5", {}), "attempt to perform arithmetic (add) on string and nil (field 'o.n')")
check(ecall(function(s, o) return o.n .. s end, "5", {}), "attempt to concatenate nil with string (field 'o.n')")
check(ecall(function(x, y) return x < y end, "x", nil), "attempt to compare string < nil (local 'y')")
check(ecall(function(a, b) return a.name < b.name end, { name = "x" }, {}), "attempt to compare string < nil (field 'b.name')")
check(ecall(function(a, b) return a.name <= b.name end, {}, { name = "x" }), "attempt to compare nil <= string (field 'a.name')")

-- operands each of a type the operation takes, together or alone, name neither
check(ecall(function(p) return p + 1 end, v3), "attempt to perform arithmetic (add) on vector and number")
check(ecall(function(c, limit) return (if c then 1 else nil) < limit end, false, 5), "attempt to compare nil < number")

-- a generic for calls what __iter returned, which no expression of the source holds
check(ecall(function(o) for _ in o do end end, setmetatable({}, { __iter = function() return nil end })), "attempt to call a nil value")

-- a value with no name the source spelled keeps the message as it was
check(ecall(function() return ({}).a.b end), "attempt to index nil with 'b' (field 'a')")
check(ecall(function() ({}):foo() end), "attempt to call missing method 'foo' of table")
check(ecall(function() return nil + 5 end), "attempt to perform arithmetic (add) on nil and number")

-- an error with a branch between the value and its use names only what every path wrote
check(ecall(function(c) local v = if c then t.a else t.nope; return v.x end, false), "attempt to index nil with 'x' (local 'v')")
check(ecall(function(c) return (if c then t.a else t.nope).x end, false), "attempt to index nil with 'x'")

return('OK')
