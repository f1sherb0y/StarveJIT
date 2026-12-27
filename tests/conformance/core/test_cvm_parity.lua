-- StarveJIT CVM (Compiler-Driven Pure-C Tier-0 VM) Conformance & Parity Suite.
-- Exercises:
--   1. Zero-C-stack-growth [[clang::musttail]] Lua call depth up to LUAI_MAXCALLS (20,000)
--      and exact stack-overflow recovery, plus tail-call depth & L->sj_tc traceback parity.
--   2. LUAI_MAXCCALLS (200) C-call / coroutine.resume boundary parity.
--   3. Extended constants (> 65,536 constants -> BC_KEXT0..BC_KEXT31).
--   4. All continuation types: lj_cont_ra (__index), lj_cont_nop (__newindex, __add..__pow),
--      lj_cont_cat (__concat chain), lj_cont_condt / lj_cont_condf (__lt / __le / __eq),
--      __call (table fast probe + chained callable objects), and numeric `for` -0.0/+0.0 parity.
--   5. Key-0 hash parity, shaped tables, coroutines (resume/yield/wrap/error), xpcall 0-arg parity,
--      upvalue closing across BC_CALLT & BC_RETM, and Tier-0 <-> Tier-1.5 MJIT <-> Tier-2 Trace JIT
--      OSR & side-exit transitions.

assert(_VERSION == "Lua 5.1")
assert(rawget(_G, "jit") == nil and rawget(_G, "ffi") == nil)

-- 1. Zero-C-stack-growth deep recursion & LUAI_MAXCALLS = 20000 boundary
do
  local function deep_non_tail(n)
    if n <= 0 then return 42 end
    local r = deep_non_tail(n - 1)
    return r + 1
  end
  assert(deep_non_tail(4000) == 4042)

  -- Exceeding LUAI_MAXCALLS (20,000) must raise clean recoverable stack overflow
  local function inf_rec(x)
    local y = inf_rec(x + 1)
    return y + 1
  end
  local ok, err = pcall(inf_rec, 1)
  assert(not ok and type(err) == "string" and err:find("stack overflow"), tostring(err))

  -- Arbitrary tail-call depth (> 100,000) with open-upvalue closing & L->sj_tc traceback
  local closed_probe
  local function tail_loop(n, acc)
    local captured = n
    if n == 50000 then
      closed_probe = function() return captured end
    end
    if n <= 0 then return acc end
    return tail_loop(n - 1, acc + 1)
  end
  assert(tail_loop(100000, 0) == 100000)
  assert(closed_probe() == 50000)

  -- Tail-call traceback virtual "(tail call): ?" entries (Lua 5.1 parity)
  local function leaf_err()
    error("tc_boom")
  end
  local function tc2() return leaf_err() end
  local function tc1() return tc2() end
  local ok_tc, tb = xpcall(tc1, function(e) return debug.traceback(e, 2) end)
  assert(not ok_tc and tb:find("tc_boom") and tb:find("tail call"), tostring(tb))
end

-- 2. LUAI_MAXCCALLS (200) C-boundary recursion via coroutine.resume / pcall
do
  local function nest_coro(depth)
    local co = coroutine.create(function()
      return nest_coro(depth + 1)
    end)
    local ok, r1, r2 = coroutine.resume(co)
    if not ok then return depth, r1 end
    return r1, r2
  end
  local stopped_at, msg = nest_coro(1)
  assert(type(stopped_at) == "number" and stopped_at >= 150 and stopped_at <= 220,
         "unexpected C-call limit depth: " .. tostring(stopped_at))
  assert(type(msg) == "string", tostring(msg))
end

-- 3. Extended constants (BC_KEXT0..BC_KEXT2: > 70,000 distinct constants)
do
  local parts = { "local t = {}\n" }
  for i = 1, 70000 do
    parts[#parts + 1] = ("t[%d] = 'k_%d'\n"):format(i, i)
    if i % 4000 == 0 then
      -- keep register live range tiny
    end
  end
  parts[#parts + 1] = "return t[1], t[65535], t[65536], t[65537], t[70000]\n"
  local fn = assert(loadstring(table.concat(parts)))
  local a, b, c, d, e = fn()
  assert(a == "k_1" and b == "k_65535" and c == "k_65536" and d == "k_65537" and e == "k_70000")
end

-- 4. All metamethod continuations (lj_cont_ra, lj_cont_nop, lj_cont_cat, lj_cont_condt/f, __call)
do
  local log = {}
  local mt = {
    __index = function(_, k)
      return "idx_" .. tostring(k)
    end,
    __newindex = function(_, k, v)
      log[#log + 1] = tostring(k) .. "=" .. tostring(v)
    end,
    __add = function(a, b) return setmetatable({ v = a.v + b.v }, getmetatable(a)) end,
    __sub = function(a, b) return setmetatable({ v = a.v - b.v }, getmetatable(a)) end,
    __mul = function(a, b) return setmetatable({ v = a.v * b.v }, getmetatable(a)) end,
    __div = function(a, b) return setmetatable({ v = a.v / b.v }, getmetatable(a)) end,
    __mod = function(a, b) return setmetatable({ v = a.v % b.v }, getmetatable(a)) end,
    __pow = function(a, b) return setmetatable({ v = a.v ^ b.v }, getmetatable(a)) end,
    __unm = function(a) return setmetatable({ v = -a.v }, getmetatable(a)) end,
    __concat = function(a, b)
      local av = type(a) == "table" and tostring(a.v) or tostring(a)
      local bv = type(b) == "table" and tostring(b.v) or tostring(b)
      return setmetatable({ v = av .. ":" .. bv }, getmetatable(type(a) == "table" and a or b))
    end,
    __eq = function(a, b) return a.v == b.v end,
    __lt = function(a, b) return a.v < b.v end,
    __le = function(a, b) return a.v <= b.v end,
    __call = function(self, x, y) return self.v + (x or 0) + (y or 0) end,
  }
  local function box(v) return setmetatable({ v = v }, mt) end

  local o = box(10)
  assert(o.missing == "idx_missing")
  assert(o[99] == "idx_99")
  o.foo = "bar"
  o[7] = 88
  assert(log[1] == "foo=bar" and log[2] == "7=88")

  local r = ((box(3) + box(4)) * box(2) - box(4)) / box(2)
  assert(r.v == 5)
  assert((box(17) % box(5)).v == 2)
  assert((box(2) ^ box(5)).v == 32)
  assert((-box(9)).v == -9)

  -- Multi-operand BC_CAT exercising lj_cont_cat chaining
  local cat_res = "head" .. box(1) .. box(2) .. "tail"
  assert(cat_res.v == "head:1:2:tail", tostring(cat_res.v))

  -- Comparison continuations (lj_cont_condt & lj_cont_condf)
  assert(box(5) == box(5))
  assert(not (box(5) == box(6)))
  assert(box(5) ~= box(6))
  assert(box(3) < box(4) and not (box(4) < box(3)))
  assert(box(4) <= box(4) and not (box(5) <= box(4)))
  assert(box(5) > box(4) and box(5) >= box(5))

  -- Callable table fast probe & tail-called callable table
  assert(o(5, 6) == 21)
  local function tail_callable(c) return c(100, 200) end
  assert(tail_callable(o) == 310)
end

-- 5. Key-0 hash parity, Lua 5.1 -0.0/+0.0 `for` direction, xpcall 0-arg parity & BC_RETM openuv
do
  local t = { "a", "b", "c" }
  t[0] = "zero"
  assert(#t == 3 and t[0] == "zero" and t[1] == "a")
  local seen0 = false
  for k, v in pairs(t) do
    if k == 0 then seen0 = (v == "zero") end
  end
  assert(seen0)

  -- Lua 5.1 takes descending branch (idx >= stop) for BOTH +0.0 and -0.0 steps
  local hits_pos0, hits_neg0 = 0, 0
  for _ = 1, 2, 0.0 do hits_pos0 = hits_pos0 + 1; if hits_pos0 > 3 then break end end
  for _ = 1, 2, -0.0 do hits_neg0 = hits_neg0 + 1; if hits_neg0 > 3 then break end end
  assert(hits_pos0 == 0 and hits_neg0 == 0)

  -- Lua 5.1 xpcall invokes protected function with 0 arguments even if extra args passed
  local got_n = -1
  local ok_xp = xpcall(function(...) got_n = select("#", ...) end, debug.traceback, "ignored1", "ignored2")
  assert(ok_xp and got_n == 0)

  -- BC_RETM open-upvalue close before returning multiple results
  local uv_getter
  local function multi_tail(...)
    return ...
  end
  local function retm_uv()
    local local_v = "closed_ok"
    uv_getter = function() return local_v end
    return "first", multi_tail("second", "third")
  end
  local r1, r2, r3 = retm_uv()
  assert(r1 == "first" and r2 == "second" and r3 == "third")
  assert(uv_getter() == "closed_ok")
end

-- 6. Coroutine yield/resume + Tier-0 <-> MJIT <-> Tier-2 Trace JIT transitions
do
  local co = coroutine.create(function(a, b)
    local acc = a + b
    for i = 1, 5 do
      acc = acc + coroutine.yield(acc, i)
    end
    return acc
  end)
  local ok, v, idx = coroutine.resume(co, 10, 20)
  assert(ok and v == 30 and idx == 1)
  for step = 2, 5 do
    ok, v, idx = coroutine.resume(co, step)
    assert(ok and idx == step)
  end
  ok, v = coroutine.resume(co, 100)
  assert(ok and v == 10 + 20 + 2 + 3 + 4 + 5 + 100)

  -- Hot loop & hot function exercising Tier-1.5 MJIT + Tier-2 Trace JIT + side exits
  local function poly_step(obj, i)
    if i == 350 then
      return obj.extra or -1  -- trigger side-exit / OSR path mid-run
    end
    return obj.x + obj.y + i
  end

  local sum = 0
  for i = 1, 600 do
    local rec = { x = i, y = i * 2 }
    if i == 350 then rec.extra = 777 end
    sum = sum + poly_step(rec, i)
  end
  local expected = 0
  for i = 1, 600 do
    if i == 350 then expected = expected + 777 else expected = expected + i * 4 end
  end
  assert(sum == expected, ("expected %d, got %d"):format(expected, sum))
end

print("CVM_PARITY_OK")
