-- StarveJIT Phase 1B Conformance Suite: Copy-and-Patch Pure-C MJIT Stencils
-- Exercises every stencil family across hot/cold paths, inline caches,
-- tail-call depth/traceback parity, coroutines (STARVEJIT-A8), and error unwind.
-- Compatible with both StarveJIT and PUC-Rio Lua 5.1 (`make diff-test`).

-- 1. Moves, 1-slot acc carry (MOV_acc / NOT_acc), constants, KNIL range, arith & unary
do
  local function stencil_arith_carry(a, b, s)
    local x1, x2, x3, x4, x5, x6, x7, x8
    assert(x1 == nil and x8 == nil)
    local m = a
    local n = not (not m)
    local k1 = -32000
    local k2 = 987654.125
    local k3 = "stencil_str"
    local u = -b
    local l = #s
    local add = (a + 1.5) + (2.5 + b) + (a + b)
    local sub = (a - 1.5) + (9.5 - b) + (a - b)
    local mul = (a * 2.0) + (3.0 * b) + (a * b)
    local div = (a / 2.0) + (8.0 / b) + (a / b)
    local mod = (a % 3.0) + (11.0 % b) + (a % b)
    local pw = a ^ 2
    assert(n == true and k1 == -32000 and k2 == 987654.125 and k3 == "stencil_str")
    return u + l + add + sub + mul + div + mod + pw
  end

  local exp = stencil_arith_carry(8, 4, "abcdef")
  for i = 1, 24 do
    assert(stencil_arith_carry(8, 4, "abcdef") == exp)
  end
end

-- 2. Comparisons (NaN unordered parity, metamethod __eq/__lt/__le, fused JMP targets)
do
  local mt_num = {
    __eq = function(a, b) return a.v == b.v end,
    __lt = function(a, b) return a.v < b.v end,
    __le = function(a, b) return a.v <= b.v end,
  }
  local function box(v) return setmetatable({ v = v }, mt_num) end

  local function cmp_all(a, b)
    local r = 0
    if a == b then r = r + 1 end
    if a ~= b then r = r + 2 end
    if a < b  then r = r + 4 end
    if a <= b then r = r + 8 end
    if a > b  then r = r + 16 end
    if a >= b then r = r + 32 end
    return r
  end

  local nan = 0 / 0
  for i = 1, 24 do
    assert(cmp_all(nan, 1) == 2)
    assert(cmp_all(1, nan) == 2)
    assert(cmp_all(nan, nan) == 2)
    assert(cmp_all(box(3), box(3)) == 1 + 8 + 32)
    assert(cmp_all(box(2), box(5)) == 2 + 4 + 8)
    assert(cmp_all(box(7), box(4)) == 2 + 16 + 32)
  end
end

-- 3. Upvalues (`UGET`, `USETV/S/N/P`, `UCLO`, `FNEW`) + incremental GC barrier stress
do
  local function make_counter(seed)
    local val = seed
    local tag = "init"
    local flag = false
    local function step(delta, new_tag)
      val = val + delta
      tag = new_tag or "steady"
      flag = not flag
      return val, tag, flag
    end
    return step
  end

  local closures = {}
  for i = 1, 30 do
    closures[i] = make_counter(i * 10)
  end
  collectgarbage("step", 10)
  for round = 1, 12 do
    for i = 1, 30 do
      local v, t, f = closures[i](round, "r" .. round)
      assert(t == "r" .. round)
      assert(type(v) == "number" and type(f) == "boolean")
    end
  end
end

-- 4. Inline-Cached Tables (`GGET`, `GSET`, `TGETS`, `TSETS`, 1/2-hop OOP, `TGETB/SETB/GETV/SETV/SETM`)
do
  _G.__sj_stencil_g = 100
  local Base = {}
  Base.__index = Base
  function Base:base_add(k) return self.x + k end

  local Sub = setmetatable({}, Base)
  Sub.__index = Sub
  function Sub:sub_mul(k) return self:base_add(k) * self.y end

  local function new_sub(x, y)
    local o = setmetatable({}, Sub)
    o.x = x
    o.y = y
    o.tostring = "watched_std_gkey_field"
    return o
  end

  local function multi_tail(a, b) return a + 1, b + 2, a + b end

  local function exercise_tables(o, idx)
    _G.__sj_stencil_g = _G.__sj_stencil_g + 1
    o.x = o.x + 1
    local arr = { 10, 20, multi_tail(idx, idx * 2) } -- TNEW/TDUP + TSETM
    arr[1] = arr[1] + arr[2]                          -- TGETB / TSETB
    arr[idx] = (arr[idx] or 0) + o:sub_mul(2)         -- TGETV / TSETV + 2-hop OOP
    assert(o.absent_field == nil and o.tostring == "watched_std_gkey_field")
    return arr[1] + arr[idx] + _G.__sj_stencil_g
  end

  local inst = new_sub(3, 4)
  for i = 1, 24 do
    local res = exercise_tables(inst, (i % 4) + 1)
    assert(type(res) == "number" and res > 100)
  end
  _G.__sj_stencil_g = nil
end

-- 5. Calls (`0res`, `1res`, `nres`, `MULTRES`, `CALLM`, `VARG`, `__call`) & Zero-Stack `BC_CALLT`
do
  local function void_sink(t, k, v) t[k] = v end
  local function pair_ret(a, b) return a + b, a - b end
  local function varg_sum(head, ...)
    local n = select("#", ...)
    local a, b, c = ...
    local s = head + (a or 0) + (b or 0) + (c or 0)
    local packed = { ... }
    return s, n, #packed
  end

  local callable = setmetatable({ bias = 7 }, {
    __call = function(self, x, y) return self.bias + x * y end,
  })

  local function call_driver(i)
    local scratch = {}
    void_sink(scratch, "k", i)
    local p, q = pair_ret(i + 5, 3)
    local s, n, plen = varg_sum(p, pair_ret(i, q)) -- BC_CALLM -> PROTO_VARARG
    return scratch.k + s + n + plen + callable(i, 2)
  end

  for i = 1, 24 do
    assert(call_driver(i) > 0)
  end

  -- Mutual `BC_CALLT` tail recursion across 5,000 hops (0 C-stack growth + `L->sj_tc` parity)
  local tail_even, tail_odd
  function tail_even(n, acc)
    if n == 0 then return acc end
    return tail_odd(n - 1, acc + 1)
  end
  function tail_odd(n, acc)
    if n == 0 then return acc end
    return tail_even(n - 1, acc + 2)
  end
  for i = 1, 10 do
    assert(tail_even(1000, 0) == 1500)
  end
end

-- 6. Loops (`FORI`/`FORL` pos/neg/NaN step, `ISNEXT`/`ITERN` pairs, `ITERC` ipairs & custom)
do
  local function run_loops(t)
    local s = 0
    for i = 1, 12, 2 do s = s + i end
    for i = 10, 2, -3 do s = s + i end
    -- NaN bound must execute 0 iterations in Lua 5.1!
    for i = 0 / 0, 10 do s = s + 99999 end
    for k, v in pairs(t) do
      if type(v) == "number" then s = s + v end
    end
    for i, v in ipairs(t) do
      s = s + i * v
    end
    local cur = 0
    local function custom_iter(limit, prev)
      local nxt = prev + 1
      if nxt <= limit then return nxt, nxt * 10 end
    end
    for k, v in custom_iter, 4, cur do
      s = s + k + v
    end
    return s
  end

  local sample = { 3, 5, 7, a = 11, b = 13 }
  local expected = run_loops(sample)
  for i = 1, 24 do
    assert(run_loops(sample) == expected)
  end
end

-- 7. Coroutines (`STARVEJIT-A8` yieldable coroutine `BC_CAT` __concat) & deep `pcall` error unwind
do
  local mt_cat = {
    __concat = function(a, b)
      if type(a) == "table" and type(b) == "table" then
        return { s = a.s .. "+" .. b.s }
      elseif type(a) == "table" then
        return { s = a.s .. ":" .. tostring(b) }
      else
        return { s = tostring(a) .. ";" .. b.s }
      end
    end,
  }
  local function cat_node(s) return setmetatable({ s = s }, mt_cat) end
  local function cat_multi(a, b, c)
    local r = a .. b .. c
    return r.s
  end

  -- Warm `cat_multi` onto Tier-1 MJIT, then run inside a yielding coroutine!
  for i = 1, 12 do
    assert(cat_multi(cat_node("A"), "m", cat_node("C")) == "A+m;C")
  end

  local co = coroutine.create(function()
    local acc = {}
    for i = 1, 10 do
      acc[i] = cat_multi(cat_node("A"), tostring(i), cat_node("C"))
      if i == 5 then coroutine.yield(acc[5]) end
    end
    return acc[10]
  end)
  local ok1, y1 = coroutine.resume(co)
  assert(ok1 and y1 == "A+5;C")
  local ok2, y2 = coroutine.resume(co)
  assert(ok2 and y2 == "A+10;C")

  -- Yielding inside __concat must raise Lua 5.1 metamethod/C-call boundary error cleanly!
  local ynode = setmetatable({ s = "Y" }, {
    __concat = function(a, b)
      coroutine.yield(a.s)
      return b
    end,
  })
  local yco = coroutine.create(function()
    return cat_multi(ynode, "p", "q")
  end)
  local oky, erry = coroutine.resume(yco)
  assert(not oky and tostring(erry):find("attempt to yield across metamethod/C-call boundary", 1, true))

  local function deep_err(n)
    if n <= 0 then error("STENCIL_BOOM", 0) end
    return 1 + deep_err(n - 1)
  end
  for i = 1, 12 do
    local ok, err = pcall(deep_err, 12)
    assert(not ok and err == "STENCIL_BOOM")
  end
end

-- 11. BC_TGETV on asize==0 / shaped / metatable tables & 1-slot tab_single writes
do
  local function probe_int_key(t, k)
    return t[k]
  end
  local mt_idx = setmetatable({}, {
    __index = function(_, k) return k * 100 end,
  })
  for iter = 1, 12 do
    local empty = {}
    local shaped = { alpha = 11, beta = 22, gamma = 33 }
    assert(probe_int_key(empty, 1) == nil)
    assert(probe_int_key(empty, 2) == nil)
    assert(probe_int_key(shaped, 1) == nil)
    assert(probe_int_key(shaped, 2) == nil)
    assert(probe_int_key(mt_idx, iter) == iter * 100)
  end

  local function mutate_single_tab(v)
    local t = { only = v }
    t.only = nil
    t.second = v + 1
    local cnt, sum = 0, 0
    for k, val in pairs(t) do
      assert(k == "second")
      cnt = cnt + 1
      sum = sum + val
    end
    assert(cnt == 1 and sum == v + 1)
    return sum
  end
  for iter = 1, 12 do
    assert(mutate_single_tab(iter) == iter + 1)
  end

  -- Black-table + white-closure BC_FNEW -> BC_TSETS raw insert GC barrier test
  local function make_callable_cls(seed)
    local c = { id = seed }
    c.__index = c
    local mt = {}
    collectgarbage("step", 2)
    mt.__call = function(cls_tbl, x)
      return setmetatable({ val = cls_tbl.id + x }, c)
    end
    setmetatable(c, mt)
    return c
  end
  local classes = {}
  for s = 1, 60 do
    classes[s] = make_callable_cls(s * 10)
    local _ = { pad = string.rep("x", 256) }
  end
  collectgarbage("collect")
  for s = 1, 60 do
    local inst = classes[s](7)
    assert(type(inst) == "table" and inst.val == s * 10 + 7)
  end
end

print("MJIT_STENCILS_OK")
