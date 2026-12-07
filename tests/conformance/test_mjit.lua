-- StarveJIT Conformance Suite: Tier-1 Baseline Method JIT (MJIT)
-- Tests every bytecode category, DWARF error unwinding & exact line numbers,
-- pcall/xpcall, coroutines across Tier-1 frames, upvalue closing (UCLO),
-- varargs (...), mutual tail calls (CALLT), all metamethods, GC & IC epoch
-- invalidation, debug hooks mid-execution OSR, and Tier-2 loop coexistence.

-- Helper to warm any function well past STARVEJIT_MJIT_HOTFUNC (default 4).
local function warm(fn, n, ...)
  local res
  for i = 1, (n or 12) do
    res = fn(...)
  end
  return res
end

-- 1. Constants, moves, unary, binary arithmetic, IEEE-754 & NaN semantics
do
  local function arith_all(a, b, s)
    local c1 = 12345          -- KSHORT
    local c2 = 123456.75      -- KNUM
    local c3 = "hello"        -- KSTR
    local p1, p2, p3 = nil, false, true  -- KPRI / KNIL
    local u1 = -a             -- UNM
    local u2 = not b          -- NOT
    local u3 = #s             -- LEN (string)
    local r1 = (a + 3.5) + (2.5 + b) + (a + b)       -- ADDVN/NV/VV
    local r2 = (a - 1.5) + (10.5 - b) + (a - b)      -- SUBVN/NV/VV
    local r3 = (a * 2.0) + (3.0 * b) + (a * b)       -- MULVN/NV/VV
    local r4 = (a / 2.0) + (12.0 / b) + (a / b)      -- DIVVN/NV/VV
    local r5 = (a % 3.0) + (11.0 % b) + (a % b)      -- MODVN/NV/VV
    local r6 = a ^ 2                                 -- POW
    assert(c1 == 12345 and c2 == 123456.75 and c3 == "hello")
    assert(p1 == nil and p2 == false and p3 == true)
    assert(u1 == -a and u2 == false and u3 == 5)
    return r1 + r2 + r3 + r4 + r5 + r6
  end
  local expected = arith_all(6, 4, "abcde")
  for i = 1, 20 do
    assert(arith_all(6, 4, "abcde") == expected)
  end

  -- NaN comparison parity across ISLT/ISGE/ISLE/ISGT/ISEQV/ISNEV/ISEQN/ISNEN
  local function cmp_nan(x, y)
    local out = 0
    if x < y then out = out + 1 end
    if x <= y then out = out + 2 end
    if x > y then out = out + 4 end
    if x >= y then out = out + 8 end
    if x == y then out = out + 16 end
    if x ~= y then out = out + 32 end
    if x == 0 then out = out + 64 end
    if x ~= 0 then out = out + 128 end
    return out
  end
  local nan = 0 / 0
  for i = 1, 20 do
    assert(cmp_nan(nan, 0) == 32 + 128)
    assert(cmp_nan(0, nan) == 32 + 64)
    assert(cmp_nan(nan, nan) == 32 + 128)
    assert(cmp_nan(-0.0, 0.0) == 2 + 8 + 16 + 64)
    assert(cmp_nan(1, 2) == 1 + 2 + 32 + 128)
    assert(cmp_nan(2, 1) == 4 + 8 + 32 + 128)
  end

  -- String comparisons & ISTC/ISFC short-circuit boolean expressions
  local function short_circuit(a, b, c)
    local x = a and b or c
    local y = (a or b) and c
    local lt = ("apple" < "banana")
    local le = ("apple" <= "apple")
    return x, y, lt, le
  end
  for i = 1, 20 do
    local x, y, lt, le = short_circuit(false, 10, 20)
    assert(x == 20 and y == 20 and lt == true and le == true)
    x, y = short_circuit(false, false, 20)
    assert(x == 20 and y == false)
    x, y = short_circuit(true, 10, 20)
    assert(x == 10 and y == 20)
  end
end

-- 2. Diamond control-flow merge (if/elseif/else chains without trace explosion)
do
  local function branchy(k, x)
    local acc = 0
    if k == "a" then
      acc = x + 1
    elseif k == "b" then
      acc = x * 2
    elseif k == "c" then
      acc = x - 3
    elseif k == "d" then
      acc = x / 2
    elseif k == "e" then
      acc = x + 100
    else
      acc = -x
    end
    if acc > 10 then
      acc = acc + 5
    else
      acc = acc - 5
    end
    return acc
  end
  local keys = { "a", "b", "c", "d", "e", "z" }
  for i = 1, 60 do
    local k = keys[(i % #keys) + 1]
    local r = branchy(k, i)
    local exp
    if k == "a" then exp = i + 1
    elseif k == "b" then exp = i * 2
    elseif k == "c" then exp = i - 3
    elseif k == "d" then exp = i / 2
    elseif k == "e" then exp = i + 100
    else exp = -i end
    exp = (exp > 10) and (exp + 5) or (exp - 5)
    assert(r == exp)
  end
end

-- 3. Exact error line numbers, debug.traceback, pcall & xpcall across deep Tier-1 recursion
do
  local err_line
  local function boom_inner(depth)
    if depth > 0 then
      return boom_inner(depth - 1) + 1
    end
    err_line = debug.getinfo(1, "l").currentline + 1
    error("MJIT_BOOM")
  end
  local function boom_mid(d)
    return boom_inner(d) + 0
  end
  local function boom_top(d)
    return boom_mid(d) + 0
  end

  -- Warm all three functions so they compile to Tier-1!
  for i = 1, 10 do
    local ok, msg = pcall(boom_top, 5)
    assert(not ok and msg:find("MJIT_BOOM", 1, true))
    assert(msg:find(":" .. tostring(err_line) .. ":", 1, true),
           "Expected exact line " .. tostring(err_line) .. " in: " .. tostring(msg))
  end

  -- Deep xpcall with traceback verifying all frames + line numbers!
  local tb
  local ok, res = xpcall(function()
    return boom_top(12) + 0
  end, function(e)
    tb = debug.traceback(e, 2)
    return "CAUGHT:" .. tostring(e)
  end)
  assert(not ok and res:find("CAUGHT:", 1, true) and res:find("MJIT_BOOM", 1, true))
  assert(tb:find("boom_inner", 1, true) and tb:find("boom_mid", 1, true) and tb:find("boom_top", 1, true))
  assert(tb:find(":" .. tostring(err_line) .. ":", 1, true))

  -- Error thrown from arithmetic / table index inside Tier-1
  local function bad_index(t)
    return t.x
  end
  for i = 1, 10 do
    assert(bad_index({ x = 7 }) == 7)
  end
  local ok2, msg2 = pcall(bad_index, nil)
  assert(not ok2 and msg2:find("nil", 1, true))
end

-- 4. Coroutines: coroutine.yield / resume across deep Tier-1 frames + pcall + metamethods!
do
  local function co_leaf(n)
    local sum = 0
    for i = 1, n do
      local v = coroutine.yield(i * 10)
      sum = sum + v
    end
    return sum
  end
  local function co_mid(n)
    return co_leaf(n) + 1
  end
  local function co_top(n)
    return co_mid(n) * 2
  end

  -- Warm in multiple coroutines so co_top, co_mid, co_leaf all compile to Tier-1!
  for run = 1, 10 do
    local co = coroutine.create(co_top)
    local ok, y1 = coroutine.resume(co, 3)
    assert(ok and y1 == 10)
    local ok2, y2 = coroutine.resume(co, 100)
    assert(ok2 and y2 == 20)
    local ok3, y3 = coroutine.resume(co, 200)
    assert(ok3 and y3 == 30)
    local ok4, final = coroutine.resume(co, 300)
    assert(ok4 and final == ((100 + 200 + 300) + 1) * 2)
  end

  -- Yield inside pcall inside Tier-1!
  local function co_pcall_fn(x)
    local ok, r = pcall(function(a)
      local b = coroutine.yield(a + 1)
      return b * 3
    end, x)
    assert(ok)
    return r + 5
  end
  for run = 1, 10 do
    local co = coroutine.create(co_pcall_fn)
    local ok1, v1 = coroutine.resume(co, 7)
    assert(ok1 and v1 == 8)
    local ok2, v2 = coroutine.resume(co, 10)
    assert(ok2 and v2 == 35)
  end

  -- Yield inside __index metamethod called from Tier-1!
  local yield_mt = {
    __index = function(t, k)
      local v = coroutine.yield("mm:" .. k)
      return v
    end
  }
  local function co_mm_get(obj)
    return obj.alpha + obj.beta
  end
  for run = 1, 10 do
    local obj = setmetatable({}, yield_mt)
    local co = coroutine.create(co_mm_get)
    local ok1, k1 = coroutine.resume(co, obj)
    assert(ok1 and k1 == "mm:alpha")
    local ok2, k2 = coroutine.resume(co, 11)
    assert(ok2 and k2 == "mm:beta")
    local ok3, res = coroutine.resume(co, 31)
    assert(ok3 and res == 42)
  end
end

-- 5. Upvalues (UGET/USETV/USETS/USETN/USETP/UCLO/FNEW)
do
  local function make_closures(n)
    local list = {}
    for i = 1, n do
      local v = i
      local tag = "init"
      list[i] = function(op, arg)
        if op == "add" then
          v = v + arg
          return v
        elseif op == "setstr" then
          tag = "updated"
          return tag
        elseif op == "setnum" then
          v = 999
          return v
        elseif op == "clear" then
          tag = nil
          return tag
        end
        return v, tag
      end
    end
    return list
  end
  for run = 1, 10 do
    local list = make_closures(5)
    assert(list[1]("add", 10) == 11)
    assert(list[5]("add", 10) == 15)
    assert(list[2]("setstr") == "updated")
    assert(list[3]("setnum") == 999)
    assert(list[2]("clear") == nil)
    local v, t = list[4]("get")
    assert(v == 4 and t == "init")
  end
end

-- 6. Varargs (PROTO_VARARG, VARG, CALLM, RETM, TSETM)
do
  local function sum_varg(head, ...)
    local t = { head, ... }   -- TSETM
    local s = 0
    for i = 1, #t do s = s + t[i] end
    return s, select("#", ...)
  end
  local function forward_retm(a, ...)
    return a, ...             -- RETM
  end
  local function callm_wrapper(...)
    return sum_varg(10, forward_retm(...))   -- CALLM + CALLMT
  end
  for i = 1, 20 do
    local s, cnt = sum_varg(1, 2, 3, 4, 5)
    assert(s == 15 and cnt == 4)
    local r1, r2, r3 = forward_retm("x", 10, 20)
    assert(r1 == "x" and r2 == 10 and r3 == 20)
    local cs, ccnt = callm_wrapper(1, 2, 3)
    assert(cs == 16 and ccnt == 3)
  end
end

-- 7. Mutual tail calls (CALLT) in O(1) C stack + Lua 5.1 tail-call traceback
do
  local tc_a, tc_b
  function tc_a(n)
    if n <= 0 then return "A_DONE" end
    return tc_b(n - 1)
  end
  function tc_b(n)
    if n <= 0 then return "B_DONE" end
    return tc_a(n - 1)
  end
  -- 50,000 mutual tail calls would blow any C stack if not O(1)!
  for i = 1, 10 do
    assert(tc_a(50000) == "A_DONE")
    assert(tc_b(50001) == "A_DONE")
  end

  -- Verify tail call preserves Lua 5.1 "(tail call): ?" in debug.traceback
  local function tc_err()
    return debug.traceback("TC_TRACE", 1)
  end
  local function tc_mid()
    return tc_err()
  end
  for i = 1, 10 do
    local tr = tc_mid()
    assert(tr:find("tail call", 1, true), "Missing tail call in traceback:\n" .. tr)
  end
end

-- 8. Tables, Inline Caches, OOP self-indexing, Metamethods, GC & IC Epoch Invalidation!
do
  -- Self-indexing OOP class (DST Class() pattern)
  local function make_class(name, bonus)
    local C = {}
    C.__index = C
    function C:compute(x)
      return self.base + x + bonus
    end
    C.name = name
    return C
  end

  local classes = {}
  for i = 1, 20 do
    classes[i] = make_class("Cls" .. i, i)
  end

  local function poly_dispatch(obj, x)
    return obj:compute(x) + obj.base
  end

  -- Run polymorphic dispatch across 20 classes (tests both IC hit and IC miss/update!)
  for iter = 1, 50 do
    for i = 1, 20 do
      local o = setmetatable({ base = i * 10 }, classes[i])
      assert(poly_dispatch(o, 5) == i * 10 + 5 + i + i * 10)
    end
  end

  -- GC & IC Epoch Invalidation Stress:
  -- Populate IC with a metatable, drop all references to the metatable, collectgarbage(),
  -- allocate fresh metatables (reusing freed memory!), and verify ZERO stale IC hits / UAF!
  local function read_magic(o)
    return o.magic
  end
  for round = 1, 30 do
    local mt = {}
    mt.__index = mt
    mt.magic = round * 100 + 7
    local obj = setmetatable({}, mt)
    for k = 1, 10 do
      assert(read_magic(obj) == round * 100 + 7)
    end
    -- Drop mt & obj and force full GC so mt is freed (bumping sj_mjit_gc_epoch!)
    mt = nil
    obj = nil
    collectgarbage("collect")
    -- Also mutate a live self-indexing metatable to verify SJ_TAB_SELFIDX_BIT invalidation!
    local mt2 = {}
    mt2.__index = mt2
    mt2.magic = 42
    local obj2 = setmetatable({}, mt2)
    assert(read_magic(obj2) == 42)
    mt2.__index = { magic = 99 }   -- Clears SJ_TAB_SELFIDX_BIT!
    assert(read_magic(obj2) == 99)
  end

  -- TGETB/TSETB/TGETV/TSETV including key 0 (StarveJIT Lua 5.1 hash-part parity!)
  local function arr_ops(t, idx, v)
    t[0] = v + 100
    t[1] = v
    t[2] = v + 1
    t[idx] = v + 2
    return t[0] + t[1] + t[2] + t[idx]
  end
  for i = 1, 20 do
    local t = { 1, 2, 3, 4 }
    assert(arr_ops(t, 3, i) == (i + 100) + i + (i + 1) + (i + 2))
  end

  -- __add, __sub, __eq, __lt, __le, __concat, __call, __newindex, __len
  local box_mt
  box_mt = {
    __add = function(a, b) return setmetatable({ v = a.v + b.v }, box_mt) end,
    __eq = function(a, b) return a.v == b.v end,
    __lt = function(a, b) return a.v < b.v end,
    __le = function(a, b) return a.v <= b.v end,
    __concat = function(a, b) return tostring(a.v) .. "-" .. tostring(b.v) end,
    __call = function(a, k) return a.v * k end,
    __newindex = function(a, k, val) rawset(a, "mm_" .. k, val) end,
  }
  local function mm_exercise(a, b)
    local c = a + b
    local eq = (a == setmetatable({ v = a.v }, box_mt))
    local lt = (a < b)
    local le = (a <= b)
    local cat = a .. b
    local callv = a(3)
    a.extra = 77
    return c.v, eq, lt, le, cat, callv, a.mm_extra
  end
  for i = 1, 20 do
    local a = setmetatable({ v = 10 }, box_mt)
    local b = setmetatable({ v = 25 }, box_mt)
    local cv, eq, lt, le, cat, callv, mmex = mm_exercise(a, b)
    assert(cv == 35 and eq == true and lt == true and le == true and
           cat == "10-25" and callv == 30 and mmex == 77)
  end
end

-- 9. Loops (FORI/FORL, pairs/ISNEXT/ITERN/ITERL, custom iterator/ITERC, while/LOOP)
--    AND Tier-2 Tracing JIT Coexistence!
do
  local function sum_for(n)
    local s = 0
    for i = 1, n do
      s = s + i
    end
    for i = n, 1, -2 do
      s = s + i
    end
    return s
  end
  for run = 1, 10 do
    assert(sum_for(10) == 55 + (10 + 8 + 6 + 4 + 2))
  end
  -- Hot loop (10,000 iters) inside Tier-1 function -> OSR-exits cleanly into Tier-2!
  assert(sum_for(10000) == 50005000 + 25005000)

  -- pairs() (ISNEXT/ITERN) + custom iterator (ITERC)
  local function sum_pairs(t)
    local s = 0
    for k, v in pairs(t) do
      s = s + v
    end
    return s
  end
  local function custom_iter(lim)
    local i = 0
    return function()
      i = i + 1
      if i <= lim then return i, i * 2 end
    end
  end
  local function sum_custom(n)
    local s = 0
    for k, v in custom_iter(n) do
      s = s + k + v
    end
    return s
  end
  local pt = { a = 1, b = 2, c = 3, 10, 20, 30 }
  for run = 1, 20 do
    assert(sum_pairs(pt) == 66)
    assert(sum_custom(5) == 45)
  end
end

-- 10. Debug hooks enabled mid-execution inside Tier-1 (OSR exit parity!)
do
  local hook_lines = 0
  local function hooked_work(n)
    local s = 0
    for i = 1, n do
      s = s + i
      if i == 5 then
        debug.sethook(function() hook_lines = hook_lines + 1 end, "l")
      end
    end
    debug.sethook()
    return s
  end
  -- Warm first without triggering hook, then trigger hook mid-loop!
  for run = 1, 10 do
    assert(hooked_work(3) == 6)
  end
  hook_lines = 0
  assert(hooked_work(10) == 55)
  assert(hook_lines >= 5, "Debug line hook did not fire after mid-loop enable: " .. hook_lines)
end

-- 11. GC stress during Tier-1 execution (allocation + barrier + stack resize)
do
  local function gc_alloc_stress(n)
    local acc = {}
    for i = 1, n do
      local t = { a = i, b = "s" .. i }
      acc[i] = t
    end
    return #acc, acc[n].a
  end
  for run = 1, 10 do
    local len, last = gc_alloc_stress(200)
    assert(len == 200 and last == 200)
  end
  collectgarbage("collect")
end

-- 12. ALL LJLIB_LUA (BC_ISTYPE/BC_ISNUM) and LJLIB_ASM fast functions called from Tier-1!
do
  local function call_all_builtins(t, s, x)
    -- LJLIB_LUA builtins (use BC_ISTYPE / BC_ISNUM / BC_TGETR / BC_TSETR)
    local n = table.getn(t)
    assert(n == 3)
    local fsum = 0
    table.foreachi(t, function(i, v) fsum = fsum + i * v end)
    assert(fsum == 1 * 10 + 2 * 20 + 3 * 30)
    local ksum = 0
    table.foreach(t, function(k, v) ksum = ksum + v end)
    assert(ksum == 60)
    assert(string.len(s) == 5)
    assert(string.len(12345) == 5) -- BC_ISTYPE number->string coercion!
    assert(math.abs(math.deg(math.rad(x)) - x) < 1e-9)
    assert(math.abs(math.deg("3.141592653589793") - 180) < 1e-9) -- BC_ISNUM str->num!

    -- LJLIB_ASM fast functions (ffid > FF_C)
    assert(type(t) == "table" and type(s) == "string" and type(x) == "number")
    rawset(t, "rk", x)
    assert(rawget(t, "rk") == x)
    rawset(t, "rk", nil)
    local mt = { tag = 7 }
    assert(setmetatable(t, mt) == t and getmetatable(t) == mt)
    setmetatable(t, nil)
    assert(select("#", 1, 2, 3) == 3 and select(2, "a", "b", "c") == "b")
    assert(tonumber("42") == 42 and tostring(42) == "42")
    assert(math.abs(-x) == x and math.floor(3.7) == 3 and math.ceil(3.2) == 4)
    assert(math.sqrt(16) == 4 and math.min(5, 2, 8) == 2 and math.max(5, 2, 8) == 8)
    assert(string.byte("ABC", 2) == 66 and string.char(65, 66) == "AB" and string.sub(s, 2, 4) == "bcd")
    local a, b, c = unpack(t)
    assert(a == 10 and b == 20 and c == 30)
    local nk, nv = next(t)
    assert(nk ~= nil and nv ~= nil)
    local psum, isum = 0, 0
    for _, v in pairs(t) do psum = psum + v end
    for _, v in ipairs(t) do isum = isum + v end
    assert(psum == 60 and isum == 60)
    assert(assert(99) == 99)
    local ok1, r1 = pcall(table.getn, t)
    assert(ok1 and r1 == 3)
    local ok2, e2 = pcall(table.getn, 123)
    assert(not ok2 and tostring(e2):find("table expected", 1, true))
    local ok3, r3 = xpcall(function() return table.getn(t) + 1 end, function(e) return e end)
    assert(ok3 and r3 == 4)
    return n + fsum + psum + isum
  end

  local tbl = { 10, 20, 30 }
  for i = 1, 25 do
    assert(call_all_builtins(tbl, "abcde", 45) == 3 + 140 + 60 + 60)
  end
end

-- 13. Verify MJIT actually compiled functions when enabled (via starvejit.util)
do
  local ok, jutil = pcall(require, "starvejit.util")
  if ok and jutil and jutil.mjitstats then
    local st = jutil.mjitstats()
    if st.enabled then
      -- Only assert compiled > 0 if JIT engine is on (not -joff)
      local okj, sj = pcall(require, "starvejit")
      if okj and sj and sj.status and sj.status() then
        assert(st.compiled > 0, "Expected MJIT compiled > 0")
        assert(st.mcode_bytes > 0, "Expected MJIT mcode_bytes > 0")
      end
    end
  end
end

-- 14. V2 3-Tier Adaptive Promotion (Tier-0 -> Tier-1 -> Tier-2 BC_JFUNCF + Tier-1 caller dispatch)
do
  local function t2_promo_leaf(a, b)
    return a * 5 + b * 3 + 1
  end
  local function t1_calls_promoted(x)
    -- Both normal BC_CALL and tail-call BC_CALLT to a Tier-2 promoted callee!
    local v = t2_promo_leaf(x, x + 1)
    return t2_promo_leaf(v, 2)
  end
  -- Warm via pcall so outer loop never traces; ONLY t2_promo_leaf promotes via STUB_T2_PROMOTE.
  local sum = 0
  for i = 1, 90 do
    local ok, v = pcall(t2_promo_leaf, i, i + 2)
    assert(ok and v == i * 5 + (i + 2) * 3 + 1)
    sum = sum + v
  end
  -- Now call t2_promo_leaf from a Tier-1 compiled function (BC_CALL + BC_CALLT to BC_JFUNCF).
  for i = 1, 30 do
    local expect_inner = i * 5 + (i + 1) * 3 + 1
    local expect_outer = expect_inner * 5 + 2 * 3 + 1
    assert(t1_calls_promoted(i) == expect_outer)
  end
end

-- 15. V2 Hot FF_* Fast-Path Edge Cases (table.insert, rawget/set, get/setmt, rawequal, select, assert, type)
do
  local function v2_ff_stress(n)
    -- table.insert 2-arg fast append (growing across array sizes + GC objects) & 3-arg insert
    local arr = {}
    for i = 1, n do
      table.insert(arr, { idx = i })
    end
    assert(#arr == n and arr[n].idx == n)
    table.insert(arr, 1, { idx = 0 })
    assert(#arr == n + 1 and arr[1].idx == 0 and arr[2].idx == 1)

    -- rawget / rawset bypassing __index & __newindex + GC write barrier (white key & value on black table)
    local mm_fired = 0
    local raw_t = setmetatable({}, {
      __index = function() mm_fired = mm_fired + 1; return "MM" end,
      __newindex = function() mm_fired = mm_fired + 1 end,
    })
    local k_white = "k_" .. tostring(n)
    local v_white = { val = n }
    assert(rawset(raw_t, k_white, v_white) == raw_t)
    assert(rawget(raw_t, k_white) == v_white)
    assert(mm_fired == 0)
    rawset(raw_t, k_white, nil)
    assert(rawget(raw_t, k_white) == nil and mm_fired == 0)

    -- getmetatable / setmetatable including protected __metatable
    local prot_mt = { __metatable = "LOCKED" }
    local pt = setmetatable({}, prot_mt)
    assert(getmetatable(pt) == "LOCKED")
    local ok_prot, err_prot = pcall(setmetatable, pt, {})
    assert(not ok_prot and tostring(err_prot):find("protected metatable", 1, true))

    -- rawequal bypassing __eq
    local eq_mt = { __eq = function() return true end }
    local a1 = setmetatable({}, eq_mt)
    local a2 = setmetatable({}, eq_mt)
    assert(a1 == a2 and not rawequal(a1, a2) and rawequal(a1, a1))

    -- select negative index, out-of-range, and '#'
    assert(select("#", 10, 20, 30, 40) == 4)
    local s1, s2 = select(-2, 10, 20, 30, 40)
    assert(s1 == 30 and s2 == 40)
    assert(select(10, 1, 2) == nil)

    -- assert multi-return & falsy error
    local x1, x2, x3 = assert(11, 22, 33)
    assert(x1 == 11 and x2 == 22 and x3 == 33)
    local ok_a = pcall(assert, false, "boom")
    assert(not ok_a)

    -- type across all types
    local co = coroutine.create(function() end)
    assert(type(nil) == "nil" and type(true) == "boolean" and type(1.5) == "number")
    assert(type("hi") == "string" and type(arr) == "table" and type(v2_ff_stress) == "function")
    assert(type(co) == "thread")
    return #arr
  end
  for round = 1, 20 do
    if round % 5 == 0 then collectgarbage("step", 10) end
    assert(v2_ff_stress(30 + round) == 31 + round)
  end
end

-- 16. V2 Dynamic String-Key STUB_TGETV / STUB_TSETV Fast Paths (hits, misses, MT, tombstones, GC)
do
  local function dyn_str_ops(t, k1, k2, k_miss, v)
    t[k1] = v
    local a = t[k1]
    local b = t[k_miss]
    t[k2] = { a = a, b = b }
    return a, b, t[k2].a
  end
  local plain = { alpha = 1, beta = 2 }
  for i = 1, 30 do
    local a, b, c = dyn_str_ops(plain, "alpha", "beta", "nonexistent_" .. i, i * 10)
    assert(a == i * 10 and b == nil and c == i * 10)
  end
  -- Table with __index & __newindex + tombstone test (setting nil then setting via TSETV must trigger __newindex!)
  local ni_log = {}
  local mt_tbl = setmetatable({ exist = 10 }, {
    __index = function(_, k) return "idx:" .. k end,
    __newindex = function(self, k, v) ni_log[#ni_log + 1] = k; rawset(self, k, v) end,
  })
  local function dyn_mm_ops(t, k_ex, k_new, v)
    local r1 = t[k_ex]
    local r2 = t[k_new]
    t[k_ex] = nil      -- tombstone!
    t[k_ex] = v        -- must fire __newindex because slot is tombstone!
    return r1, r2, t[k_ex]
  end
  for i = 1, 15 do
    ni_log = {}
    local r1, r2, r3 = dyn_mm_ops(mt_tbl, "exist", "missing", i + 100)
    assert(r2 == "idx:missing" and r3 == i + 100 and #ni_log == 1 and ni_log[1] == "exist")
    assert(r1 == (i == 1 and 10 or (i + 99)))
  end
end

-- 17. V3 Generic Property-Proxy Metatable Fast-Path (SJ_TAB_PROP_PROXY) Exhaustive Parity!
do
  local function pp_index(t, k)
    local p = rawget(t, "_")[k]
    if p ~= nil then
      return p[1]
    end
    return getmetatable(t)[k]
  end
  local function pp_newindex(t, k, v)
    local p = rawget(t, "_")[k]
    if p == nil then
      rawset(t, k, v)
    else
      local old = p[1]
      p[1] = v
      p[2](t, v, old)
    end
  end
  local function pp_onreadonly(t, v, old)
    assert(v == old, "Cannot change read only property")
  end

  local setter_log = {}
  local cls = { __index = pp_index, __newindex = pp_newindex }
  function cls:Sum()
    return self.a + self.b + self.temp
  end

  local function exercise_pp(i)
    local o = { _ = {
      temp = { 0, function(self, v, old) setter_log[#setter_log + 1] = old .. "->" .. v end },
      ro   = { 42, pp_onreadonly },
    } }
    setmetatable(o, cls)
    o.a = i
    o.b = i * 2
    o.temp = i + 5
    assert(o.a == i and o.b == i * 2 and o.temp == i + 5 and o.ro == 42)
    assert(o:Sum() == i + i * 2 + (i + 5))
    -- Read-only setter must still throw via exact Lua __newindex!
    o.ro = 42
    local ok_ro, err_ro = pcall(function() o.ro = 99 end)
    assert(not ok_ro and tostring(err_ro):find("Cannot change read only property", 1, true))
    -- Runtime addsetter / removesetter mutation on t._ (Insight-style dynamic props!)
    local dyn_hit = 0
    o._.dyn = { 10, function(_, v) dyn_hit = v end }
    o.dyn = 77
    assert(o.dyn == 77 and dyn_hit == 77)
    rawset(o, "dyn", o._.dyn[1])
    o._.dyn = nil
    o.dyn = 88
    assert(o.dyn == 88 and dyn_hit == 77)
    return o
  end

  -- Test across Interpreter, Tier-1, Tier-2, AND GC write barriers (old/black object + white fields)
  local keep = {}
  for i = 1, 80 do
    setter_log = {}
    local o = exercise_pp(i)
    assert(#setter_log == 1 and setter_log[1] == ("0->" .. tostring(i + 5)))
    if i == 10 then
      keep[1] = o
      collectgarbage("collect")  -- promote keep[1] to black/old
    end
  end
  -- Write young/white string key & table value onto old/black prop-proxy object -> verify GC barrier!
  local wkey = "white_key_" .. tostring(12345)
  local wval = { payload = "alive_after_gc" }
  keep[1][wkey] = wval
  wval = nil
  collectgarbage("collect")
  collectgarbage("collect")
  assert(keep[1][wkey].payload == "alive_after_gc")

  -- Monkey-patching _G.rawset must immediately bypass fast-path and invoke custom rawset!
  local custom_rawset_hits = 0
  local orig_rawset = rawset
  _G.rawset = function(t, k, v)
    custom_rawset_hits = custom_rawset_hits + 1
    return orig_rawset(t, k, v)
  end
  local o_mp = setmetatable({ _ = {} }, cls)
  o_mp.mp_field = 555
  _G.rawset = orig_rawset
  assert(custom_rawset_hits >= 1 and o_mp.mp_field == 555)

  -- Debug call hook must still observe __index / __newindex calls!
  local hook_calls = 0
  local o_hk = setmetatable({ _ = {} }, cls)
  debug.sethook(function() hook_calls = hook_calls + 1 end, "c")
  o_hk.hk_x = 12
  local hk_m = o_hk.Sum
  debug.sethook()
  assert(hook_calls >= 2 and hk_m == cls.Sum and o_hk.hk_x == 12)

  -- Custom __index / __newindex that looks similar MUST NOT falsely match!
  local custom_hits = 0
  local custom_cls = {
    __index = function(t, k) custom_hits = custom_hits + 1; return "custom:" .. k end,
    __newindex = function(t, k, v) custom_hits = custom_hits + 1; rawset(t, k, v + 1) end,
  }
  local o_c = setmetatable({ _ = {} }, custom_cls)
  o_c.z = 10
  assert(o_c.z == 11 and o_c.miss == "custom:miss" and custom_hits == 2)
end

-- 18. V3 Tier-2 -> Tier-1 Native Call Bridge (BC_FNEW / PROTO_NOJIT / Recursive Callees!)
do
  -- 18a. floater._ctor pattern: mutable captured upvalue BC_FNEW called from hot Tier-2 loop
  local function floater_ctor(obj, x)
    local acc = x
    obj.inc = function(d) acc = acc + d; return acc end
    acc = acc + 10
    return acc, acc * 2
  end
  local sum1, sum2 = 0, 0
  for i = 1, 500 do
    local o = {}
    local a, b = floater_ctor(o, i)
    sum1 = sum1 + a + o.inc(3)
    sum2 = sum2 + b
  end
  local e1, e2 = 0, 0
  for i = 1, 500 do
    e1 = e1 + (i + 10) + (i + 13)
    e2 = e2 + (i + 10) * 2
  end
  assert(sum1 == e1 and sum2 == e2)

  -- 18b. Error thrown inside bridged BC_FNEW callee unwinds cleanly through Tier-2 trace!
  local function fnew_maybe_err(x)
    local c = x
    local f = function() c = c + 1; return c end
    if x == 250 then error("BRIDGE_BOOM") end
    c = c + 5
    return f()
  end
  local ok_b, err_b = pcall(function()
    local s = 0
    for i = 1, 400 do
      s = s + fnew_maybe_err(i)
    end
    return s
  end)
  assert(not ok_b and tostring(err_b):find("BRIDGE_BOOM", 1, true))

  -- 18c. Recursive tree traversal called from hot Tier-2 loop!
  local function tree_sum(node)
    local s = node.v
    if node.ch then
      for i = 1, #node.ch do
        s = s + tree_sum(node.ch[i])
      end
    end
    return s
  end
  local function make_tree(d)
    if d == 0 then return { v = 1 } end
    return { v = d, ch = { make_tree(d - 1), make_tree(d - 1) } }
  end
  local root = make_tree(4)
  local expected_one = tree_sum(root)
  local total = 0
  for i = 1, 400 do
    total = total + tree_sum(root)
  end
  assert(total == expected_one * 400)
end

print("CONFORMANCE_MJIT_OK")
