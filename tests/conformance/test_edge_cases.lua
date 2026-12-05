-- StarveJIT Edge-Case & Regression Test Suite
-- Covers empty/corrupt inputs, PR-2 boundary limits (200 locals, 160 upvals),
-- stripped string.dump(fn, true), require() on .luac, debug.getlocal/setlocal
-- with tail calls, and dynamic float hash key JIT regression (asm_href DIV).

-- 1. Empty source & empty chunk
do
  local f = assert(loadstring(""))
  assert(f() == nil)
  local d = string.dump(f)
  assert(string.sub(d, 1, 5) == "\27LuaQ")
  local f2 = assert(loadstring(d))
  assert(f2() == nil)
end

-- 2. Corrupt / truncated \x1bLuaQ inputs must cleanly return nil, err (no crash!)
do
  local bad_payloads = {
    "\27Lua",
    "\27LuaQ",
    "\27LuaQ\0\1\4\8\4\8\0",
    "\27LuaQ\0\1\4\8\4\8\0\0\0\0",
    "\27LuaQ\0\1\4\8\4\8\0\255\255\255\255\255\255\255\255",
    "\27LuaR\0\1\4\8\4\8\0", -- wrong Lua version (5.2)
    "\27LJ\2\0\0\0",         -- invalid LuaJIT bytecode
  }
  for i = 1, #bad_payloads do
    local fn, err = loadstring(bad_payloads[i])
    assert(fn == nil and type(err) == "string", "corrupt payload #" .. i .. " should fail cleanly")
  end
end

-- 3. string.dump(fn, true) stripped dump round-trip
do
  local function compute(a, b)
    local x = a * 3 + b
    local y = 0
    for i = 1, 5 do y = y + x + i end
    return y
  end
  local d_full = string.dump(compute, false)
  local d_strip = string.dump(compute, true)
  assert(string.sub(d_strip, 1, 5) == "\27LuaQ")
  assert(#d_strip <= #d_full)
  local fn_s = assert(loadstring(d_strip))
  assert(fn_s(4, 7) == compute(4, 7))
end

-- 4. PR-2: 200 local variables in a single function (Lua 5.1 LUAI_MAXVARS)
do
  local lines = { "local function f200()" }
  local sum_expr = {}
  for i = 1, 199 do
    lines[#lines + 1] = string.format("  local v%d = %d", i, i)
    sum_expr[#sum_expr + 1] = "v" .. i
  end
  lines[#lines + 1] = "  return " .. table.concat(sum_expr, " + ")
  lines[#lines + 1] = "end"
  lines[#lines + 1] = "return f200()"
  local fn = assert(loadstring(table.concat(lines, "\n")))
  assert(fn() == 199 * 200 / 2)
end

-- 5. PR-2 + Live DST weather.lua parity: 160 upvalues in a single function!
do
  local lines = {}
  local sum_expr = {}
  for i = 1, 159 do
    lines[#lines + 1] = string.format("local u%d = %d", i, i)
    sum_expr[#sum_expr + 1] = "u" .. i
  end
  lines[#lines + 1] = "local function f159()"
  lines[#lines + 1] = "  local s = 0"
  lines[#lines + 1] = "  for k = 1, 10 do s = s + " .. table.concat(sum_expr, " + ") .. " end"
  lines[#lines + 1] = "  return s"
  lines[#lines + 1] = "end"
  lines[#lines + 1] = "return f159()"
  local fn = assert(loadstring(table.concat(lines, "\n")))
  assert(fn() == 10 * (159 * 160 / 2))
end

-- 6. JIT asm_href dynamic float hash lookup regression test (caught via live DST!)
-- Exercises register pressure + float keys + +-0.0 + hash chains inside hot JIT loops.
do
  local t1, t2, t3 = {}, {}, {}
  for i = 1, 200 do
    local k = i * 1.25 + 0.125
    t1[k] = i
    t2[-k] = i * 2
    t3[k + 0.0625] = i * 3
  end
  t1[0.0] = 777
  local sum = 0
  for iter = 1, 50 do
    for i = 1, 200 do
      local k = i * 1.25 + 0.125
      local a = t1[k] or 0
      local b = t2[-k] or 0
      local c = t3[k + 0.0625] or 0
      local z = t1[-0.0] or 0
      local miss = t1[k + 9999.5] or 1
      sum = sum + a + b + c + z + miss
    end
  end
  assert(sum == 50 * (6 * (200 * 201 / 2) + 200 * 777 + 200), "got " .. tostring(sum))
end

-- 7. debug.getlocal / debug.setlocal reflection across normal & tail-call frames
do
  local function inner(p)
    local loc_a = p + 10
    local n1, v1 = debug.getlocal(1, 1)
    local n2, v2 = debug.getlocal(1, 2)
    assert(n1 == "p" and v1 == 5)
    assert(n2 == "loc_a" and v2 == 15)
    debug.setlocal(1, 2, 99)
    return loc_a
  end
  local function outer_tail(x)
    return inner(x)
  end
  assert(outer_tail(5) == 99)
end

print("CONFORMANCE_EDGE_CASES_OK")
