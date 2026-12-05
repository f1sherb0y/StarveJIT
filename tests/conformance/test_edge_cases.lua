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

-- 8. Uninitialized local registers in .luac (luac5.1 elides LOADNIL at pc==0)
do
  local function dirty(a, b, c, d) return a + b + c + d end
  local function fresh_uninit()
    local x, y, z
    return x, y, z
  end
  local function ret_leading_nil()
    return nil, 200, nil, 400
  end
  dirty(111, 222, 333, 444)
  local x, y, z = fresh_uninit()
  assert(x == nil and y == nil and z == nil, "stale stack slots leaked into uninitialized locals")
  local a, b, c, d = ret_leading_nil()
  assert(a == nil and b == 200 and c == nil and d == 400, "stale stack slot leaked into leading nil return")
end

-- 9. string.dump() BC_TSETM with nil holes, nested MULTRES, and varargs
do
  _G.__sj_ret_holes = function() return nil, 20, nil, 40, nil end
  _G.__sj_ret_nested = function(a, b, ...) return a, b, ... end
  local function make_holes()
    return { 10, _G.__sj_ret_holes() }
  end
  local function make_nested()
    return { 10, 20, _G.__sj_ret_nested(30, 40, _G.__sj_ret_holes()) }
  end
  local function make_varg(...)
    return { 10, 20, ... }
  end
  local f1 = assert(loadstring(string.dump(make_holes)))
  local t1 = f1()
  assert(t1[1] == 10 and t1[2] == nil and t1[3] == 20 and t1[4] == nil and t1[5] == 40 and t1[6] == nil)

  local f2 = assert(loadstring(string.dump(make_nested)))
  local t2 = f2()
  assert(t2[1] == 10 and t2[2] == 20 and t2[3] == 30 and t2[4] == 40 and t2[5] == nil and t2[6] == 20 and t2[7] == nil and t2[8] == 40)

  local f3 = assert(loadstring(string.dump(make_varg)))
  local t3 = f3(nil, 200, nil, 400)
  assert(t3[1] == 10 and t3[2] == 20 and t3[3] == nil and t3[4] == 200 and t3[5] == nil and t3[6] == 400)
  _G.__sj_ret_holes = nil
  _G.__sj_ret_nested = nil
end

-- 10. Child proto string.dump() preserves inherited parent chunk source (both .lua & .luac)
do
  local function child_boom() error("boom_src_check") end
  local info_orig = debug.getinfo(child_boom, "S")
  local f2 = assert(loadstring(string.dump(child_boom)))
  local info_dump = debug.getinfo(f2, "S")
  assert(info_dump.source == info_orig.source,
         "dumped child source mismatch: " .. tostring(info_dump.source) .. " vs " .. tostring(info_orig.source))
end

-- 11. math.randomseed() with unsigned 32-bit seeds >= 2^31 (no 32-bit signed saturation!)
do
  math.randomseed(3000000000)
  local a1, a2 = math.random(), math.random()
  math.randomseed(3500000000)
  local b1, b2 = math.random(), math.random()
  assert(a1 ~= b1 or a2 ~= b2, "seeds >= 2^31 collapsed to identical PRNG sequence")
  math.randomseed(3000000000)
  assert(math.random() == a1 and math.random() == a2, "seed 3000000000 not deterministic")
end

-- 12. JIT tail-call side-exit preserves Lua 5.1 virtual (tail call) frame
do
  local function tb(i)
    if i == 200 then return debug.getinfo(2, "S").what end
    return i + 1
  end
  local function ta(i) return tb(i) end
  local res
  for i = 1, 200 do res = ta(i) end
  assert(res == "tail", "JIT tail-call side-exit lost tail frame: got " .. tostring(res))
end

-- 13. locvars PC mapping accuracy in .luac tracebacks (no premature next-local name)
do
  local function callee_fail() error("locvar_err") end
  local ok, tb = xpcall(function()
    local my_func = callee_fail
    local next_local = my_func()
    return next_local
  end, debug.traceback)
  assert(not ok)
  assert(string.find(tb, "in function 'my_func'", 1, true), "bad traceback funcname: " .. tb)
end

-- 14. PR-3 / PR-1: Tail-calling C / fast functions preserves Lua caller frame
do
  -- 14a. getfenv(1) in C tailcall
  local custom = { tag = "MY_MOD", getfenv = getfenv }
  local function c_tail_fenv() return getfenv(1) end
  setfenv(c_tail_fenv, custom)
  assert(c_tail_fenv().tag == "MY_MOD", "C tailcall getfenv(1) lost caller frame")

  -- 14b. debug.getinfo(1, "Sn") in C tailcall
  local function c_tail_info() return debug.getinfo(1, "Sn") end
  local info = c_tail_info()
  assert(info.what == "Lua" and info.name == "c_tail_info",
         "C tailcall debug.getinfo(1) got " .. tostring(info.what) .. "/" .. tostring(info.name))

  -- 14c. pcall() in C tailcall preserves caller at level 3
  local function c_tail_pcall()
    return pcall(function()
      local i = debug.getinfo(3, "Sn")
      return i and i.name or "nil"
    end)
  end
  local ok_p, nm_p = c_tail_pcall()
  assert(ok_p == true and nm_p == "c_tail_pcall",
         "C tailcall pcall lost caller frame: " .. tostring(nm_p))

  -- 14d. Lua tailcall -> Lua callee -> C tailcall preserves both callee and virtual tail frame
  local function inner_c()
    return debug.getinfo(1, "Sn"), debug.getinfo(2, "Sn")
  end
  local function outer_l() return inner_c() end
  local i1, i2 = outer_l()
  assert(i1.what == "Lua" and i1.name == nil, "tail-called callee should have nil name")
  assert(i2.what == "tail" and i2.name == "", "virtual tail frame missing")

  -- 14e. Vararg caller tail-calling C function
  local function varg_c(...) return debug.getinfo(1, "Sn") end
  local vi = varg_c(10, 20, 30)
  assert(vi.what == "Lua" and vi.name == "varg_c")

  -- 14f. PROTO_FIXUP_RETURN: C tailcall BEFORE first nested closure
  local function fixup_c_tail(flag)
    if flag then return debug.getinfo(1, "Sn") end
    local x = 77
    local closure = function() return x end
    return closure()
  end
  local fi = fixup_c_tail(true)
  assert(fi.what == "Lua" and fi.name == "fixup_c_tail")
  assert(fixup_c_tail(false) == 77)

  -- 14g. Hot JIT loop with fast-function tailcall & pcall side-exit
  local function hot_abs(v) return math.abs(v) end
  local acc = 0
  for k = 1, 2000 do acc = acc + hot_abs(-k) end
  assert(acc == 2001000)

  local function hot_pcall(fn, k) return pcall(fn, k) end
  local side_name
  for k = 1, 2000 do
    local ok_h, v = hot_pcall(function(x)
      if x == 1999 then return debug.getinfo(3, "Sn").name end
      return x + 1
    end, k)
    assert(ok_h)
    if k == 1999 then side_name = v end
  end
  assert(side_name == "hot_pcall", "JIT pcall tailcall side-exit lost caller: " .. tostring(side_name))

  -- 14h. Coroutine yield in C tailcall
  local co = coroutine.create(function()
    local function helper() return coroutine.yield("ping") end
    return helper()
  end)
  local ok1, v1 = coroutine.resume(co)
  local ok2, v2 = coroutine.resume(co, "pong")
  assert(ok1 and v1 == "ping" and ok2 and v2 == "pong")
end

-- 15. PR-4: string.dump() on PROTO_FIXUP_RETURN with BC_CALLMT (cozy_bunnymanbrain pattern)
do
  local function pair_vals() return 10, 20 end
  local function add_two(a, b) return a + b end
  local function callmt_before_closure(flag)
    local captured = 5
    if flag then
      return add_two(pair_vals())
    end
    local f = function() return captured end
    return f()
  end
  local dumped = assert(string.dump(callmt_before_closure))
  assert(dumped:sub(1, 5) == "\27LuaQ")
  local f2 = assert(loadstring(dumped))
  assert(f2(false) == 5)
end

print("CONFORMANCE_EDGE_CASES_OK")
