-- StarveJIT Conformance Suite: Tier-1.5 Copy-and-Patch fused super-stencils.
-- Exercises every register-carried (`acc`) super-stencil and inline IC added to
-- `tools/stencils/*` / `vm/src/mjit/04_copy_and_patch.inc`:
--   * `BC_TGETS_IC` / `_IC_acc`: own-field IC + inline 1-hop self-indexing OOP method IC
--     (`obj:Method()`, `inst.components.health:DoDelta()`), chained `TGETS -> TGETS`,
--     `GGET/UGET -> TGETS`, `MOV func+2, obj; TGETS func, obj, k` method pairs.
--   * `BC_IST/ISF_acc`, `BC_ISEQ/ISNE_K64_acc`, `BC_ISEQN/ISNEN_acc`,
--     `BC_ISLT/ISGE/ISLE/ISGT_acca/_accd` (+ fused `JMP`, IEEE-754 NaN unordered).
--   * Inline `BC_MODVN/MODNV/MODVV` (`a - floor(a/b)*b`, -0.0 / Inf / NaN / coercion).
--   * Inline `BC_TGETV` string-key hash probe (+ `__index` / nil / shaped fallbacks).
--   * Jump-target `acc` resets, metamethod / error cold paths, OSR exits (debug hooks)
--     and Tier-2 promotion under every StarveJIT tier and reference `lua5.1`.
-- Each kernel runs >= 300 times so it is compiled by MJIT (HOTFUNC=4), promoted to
-- Tier-2 (T2_HOTFUNC=48) and then re-run, with results cross-checked every pass.

local N = 300
local fmt = string.format

local function check(cond, msg, ...)
  if not cond then error(fmt(msg, ...), 2) end
end

local function eqnum(a, b)
  if a ~= a then return b ~= b end
  if a == 0 and b == 0 then return 1 / a == 1 / b end
  return a == b
end

local function errmsg(f, ...)
  local ok, e = pcall(f, ...)
  check(not ok, "expected an error")
  return tostring(e)
end

-- 1. Inline 1-hop OOP method IC (`obj:Method()`) + own-field IC + invalidation. -----
do
  local Class = {}
  Class.__index = Class
  function Class:get() return self.v end
  function Class:add(x) self.v = self.v + x; return self.v end
  local Other = {}
  Other.__index = Other
  function Other:get() return -self.v end

  local function call_get(o) return o:get() end
  local function call_add(o, x) return o:add(x) end

  local o = setmetatable({ v = 1 }, Class)
  for i = 1, N do
    check(call_get(o) == i, "method hit %d", i)
    check(call_add(o, 1) == i + 1, "method add %d", i)
  end
  -- Own field shadows the class method (bloom bit now set on the instance).
  o.get = function() return "own" end
  for _ = 1, N do check(call_get(o) == "own", "own shadow") end
  o.get = nil
  for _ = 1, N do check(call_get(o) == o.v, "shadow removed") end
  -- Replace the class method in place (same node, same hmask).
  function Class:get() return self.v * 2 end
  for _ = 1, N do check(call_get(o) == o.v * 2, "method replaced") end
  -- Grow the class table (rehash: hmask / node_ofs change).
  for k = 1, 64 do Class["pad" .. k] = k end
  for _ = 1, N do check(call_get(o) == o.v * 2, "class rehash") end
  -- Swap the metatable (different `ic->mt`).
  setmetatable(o, Other)
  for _ = 1, N do check(call_get(o) == -o.v, "metatable swap") end
  -- `__index` turned into a function (SELFIDX cleared) and back.
  Other.__index = function(t, k) if k == "get" then return function() return "fn" end end end
  for _ = 1, N do check(call_get(o) == "fn", "__index function") end
  Other.__index = Other
  for _ = 1, N do check(call_get(o) == -o.v, "__index restored") end
  -- Method removed -> calling nil raises the stock Lua 5.1 error.
  Other.get = nil
  local e = errmsg(call_get, o)
  check(e:find("attempt to call method 'get' %(a nil value%)"), "nil method error: %s", e)
  -- Polymorphic call site across many classes (IC thrash + 1-hop refill).
  local classes = {}
  for c = 1, 24 do
    local C = {}
    C.__index = C
    local bonus = c
    function C:get() return self.v + bonus end
    classes[c] = C
  end
  local objs = {}
  for c = 1, 24 do objs[c] = setmetatable({ v = c * 10 }, classes[c]) end
  for _ = 1, 40 do
    for c = 1, 24 do check(call_get(objs[c]) == c * 11, "poly %d", c) end
  end
  -- Two-hop inheritance (Derived -> Base) still resolves through the cold walk.
  local Base = {}
  Base.__index = Base
  function Base:who() return "base" end
  local Derived = setmetatable({}, Base)
  Derived.__index = Derived
  local d = setmetatable({}, Derived)
  local function who(x) return x:who() end
  for _ = 1, N do check(who(d) == "base", "2-hop") end
  function Derived:who() return "derived" end
  for _ = 1, N do check(who(d) == "derived", "2-hop override") end
  -- Non-table receivers: string methods and userdata-free `nil` index errors.
  local function upper(s) return s:upper() end
  for _ = 1, N do check(upper("abc") == "ABC", "string method") end
  e = errmsg(upper, nil)
  check(e:find("attempt to index local 's' %(a nil value%)"), "nil receiver: %s", e)
end

-- 2. Chained `TGETS -> TGETS -> MOV -> TGETS` (DST `inst.components.health:DoDelta()`). -
do
  local Health = {}
  Health.__index = Health
  function Health:DoDelta(d) self.cur = self.cur + d; return self.cur end
  local function mk(i)
    return { GUID = i, components = { health = setmetatable({ cur = 0 }, Health) } }
  end
  local ents = {}
  for i = 1, 16 do ents[i] = mk(i) end
  local function tick(inst, d) return inst.components.health:DoDelta(d) end
  local function deep(inst) return inst.components.health.cur end
  for k = 1, N do
    for i = 1, #ents do check(tick(ents[i], 1) == k, "chain %d/%d", k, i) end
  end
  for i = 1, #ents do check(deep(ents[i]) == N, "deep read") end
  -- Missing intermediate: exact Lua 5.1 field error from the cold path.
  local bad = { components = {} }
  local e = errmsg(tick, bad, 1)
  check(e:find("attempt to index field 'health' %(a nil value%)"), "chain nil: %s", e)
  e = errmsg(deep, { components = 5 })
  check(e:find("attempt to index field 'components' %(a number value%)"), "chain num: %s", e)
  -- Intermediate with `__index` metamethod (cold TGETS from an `acc` stencil).
  local proxied = { components = setmetatable({}, { __index = function(_, k)
    if k == "health" then return setmetatable({ cur = 100 }, Health) end
  end }) }
  for _ = 1, N do check(tick(proxied, -1) == 99, "proxied chain") end
  -- GGET -> TGETS and UGET -> TGETS chains.
  SJ_SUPER_G = { inner = { val = 7 } }
  local function gchain() return SJ_SUPER_G.inner.val end
  local up = { inner = { val = 9 } }
  local function uchain() return up.inner.val end
  for _ = 1, N do
    check(gchain() == 7, "gget chain")
    check(uchain() == 9, "uget chain")
  end
  SJ_SUPER_G.inner = { val = 8 }
  up.inner = { val = 10 }
  for _ = 1, N do
    check(gchain() == 8, "gget chain update")
    check(uchain() == 10, "uget chain update")
  end
  SJ_SUPER_G = nil
end

-- 3. Truthiness / equality / numeric compares consuming the live `acc` register. --------
do
  local vals = { false, nil, 0, "", "x", {}, true, 0 / 0, -0.0 }
  local function truth(t, k)
    if t[k] then return 1 end
    return 0
  end
  local function falsy(t)
    if not t.f then return "F" end
    return "T"
  end
  for _ = 1, N do
    for k = 1, 9 do
      local v = vals[k]
      check(truth(vals, k) == ((v ~= nil and v ~= false) and 1 or 0), "IST/ISF %d", k)
      check(falsy({ f = v }) == ((v ~= nil and v ~= false) and "T" or "F"), "ISF acc %d", k)
    end
  end
  local function kind(t)
    local p = t.prefab
    if p == "pigman" then return 1 elseif p ~= "spider" then return 2 end
    if t.x == nil then return 3 end
    if t.x == true then return 4 end
    return 5
  end
  for _ = 1, N do
    check(kind({ prefab = "pigman" }) == 1, "ISEQS acc")
    check(kind({ prefab = "bee" }) == 2, "ISNES acc")
    check(kind({ prefab = "spider" }) == 3, "ISEQP nil acc")
    check(kind({ prefab = "spider", x = true }) == 4, "ISEQP true acc")
    check(kind({ prefab = "spider", x = 1 }) == 5, "ISEQP fallthrough")
  end
  local function eqn(t)
    local v = t.v
    if v == 5 then return "five" end
    if t.v ~= 0 then return "nz" end
    return "zero"
  end
  for _ = 1, N do
    check(eqn({ v = 5 }) == "five", "ISEQN")
    check(eqn({ v = 0 / 0 }) == "nz", "ISNEN NaN")
    check(eqn({ v = -0.0 }) == "zero", "ISNEN -0.0 == 0")
    check(eqn({ v = "5" }) == "nz", "ISEQN string never equal")
  end
  -- Relational compares: `KSHORT tmp; ISLT x, tmp` (accd) and `TGETS; ISGE` (acca).
  local function cmp(t)
    local r = 0
    if t.x < 4 then r = r + 1 end
    if t.x <= 6 then r = r + 2 end
    if t.x > 9 then r = r + 4 end
    if t.x >= 12 then r = r + 8 end
    if 3 < t.x then r = r + 16 end
    if not (t.x < 7) then r = r + 32 end
    return r
  end
  local function ref(x)
    local r = 0
    if x < 4 then r = r + 1 end
    if x <= 6 then r = r + 2 end
    if x > 9 then r = r + 4 end
    if x >= 12 then r = r + 8 end
    if 3 < x then r = r + 16 end
    if not (x < 7) then r = r + 32 end
    return r
  end
  local xs = { -1, 0, 3, 4, 6, 6.5, 7, 9, 9.5, 12, 1e300, -1 / 0, 1 / 0, 0 / 0, -0.0 }
  for _ = 1, 40 do
    for i = 1, #xs do
      check(cmp({ x = xs[i] }) == ref(xs[i]), "rel cmp %s", tostring(xs[i]))
    end
  end
  check(cmp({ x = 0 / 0 }) == 32, "NaN: only `not (x < 7)` holds")
  -- Mixed / metamethod operands take the cold `mjit_h_comp_fast` path.
  local e = errmsg(cmp, { x = "a" })
  check(e:find("attempt to compare"), "cmp string/number: %s", e)
  local mt = { __lt = function(a, b) return (type(a) == "table" and a.n or a) < (type(b) == "table" and b.n or b) end,
               __le = function(a, b) return (type(a) == "table" and a.n or a) <= (type(b) == "table" and b.n or b) end }
  local function tcmp(a, b)
    local r = 0
    if a.o < b.o then r = r + 1 end
    if a.o <= b.o then r = r + 2 end
    return r
  end
  local A = { o = setmetatable({ n = 1 }, mt) }
  local B = { o = setmetatable({ n = 2 }, mt) }
  for _ = 1, N do
    check(tcmp(A, B) == 3, "__lt/__le")
    check(tcmp(B, A) == 0, "__lt/__le reversed")
  end
  local function scmp(a, b) if a.s < b.s then return 1 end return 0 end
  for _ = 1, N do check(scmp({ s = "abc" }, { s = "abd" }) == 1, "string <") end
end

-- 4. Inline Lua 5.1 modulo (`a - floor(a/b)*b`). ----------------------------------------
do
  local function m_vn(a) return a % 7 end
  local function m_nv(b) return 100 % b end
  local function m_vv(a, b) return a % b end
  local function ref(a, b) return a - math.floor(a / b) * b end
  local as = { 0, -0.0, 1, -1, 5.5, -5.5, 6, 7, 8, -7, -8, 1e15 + 0.5, 2 ^ 53, -2 ^ 53,
               1 / 0, -1 / 0, 0 / 0, 3.25, -3.25, 1e-300, -1e-300 }
  local bs = { 7, -7, 2.5, -2.5, 0.5, 1, -1, 1 / 0, -1 / 0, 0, -0.0, 0 / 0, 3, 1e-300 }
  for _ = 1, 20 do
    for i = 1, #as do
      local a = as[i]
      check(eqnum(m_vn(a), ref(a, 7)), "MODVN %s", tostring(a))
      for j = 1, #bs do
        local b = bs[j]
        check(eqnum(m_vv(a, b), ref(a, b)), "MODVV %s %% %s", tostring(a), tostring(b))
      end
    end
    for j = 1, #bs do check(eqnum(m_nv(bs[j]), ref(100, bs[j])), "MODNV %s", tostring(bs[j])) end
  end
  check(1 / m_vv(-0.0, 5) == 1 / ref(-0.0, 5), "-0.0 %% 5 sign")
  check(1 / m_vv(0, -5) == 1 / ref(0, -5), "0 %% -5 sign")
  check(m_vv(5.5, 2) == 1.5 and m_vv(-5.5, 2) == 0.5, "fractional mod")
  check(m_vv("10", 3) == 1 and m_vn("9") == 2, "string coercion")
  local e = errmsg(m_vv, {}, 3)
  check(e:find("attempt to perform arithmetic"), "mod on table: %s", e)
  local mmt = { __mod = function(a, b) return "mod" end }
  local t = setmetatable({}, mmt)
  for _ = 1, N do check(m_vv(t, 3) == "mod" and m_vn(t) == "mod", "__mod") end
  local acc = 0
  local function loopmod(n) local s = 0 for i = 1, n do s = s + (i * 7) % 13 end return s end
  for _ = 1, 20 do acc = loopmod(1000) end
  local want = 0
  for i = 1, 1000 do want = want + ref(i * 7, 13) end
  check(acc == want, "loop mod")
end

-- 5. Inline `BC_TGETV` string-key hash probe. ------------------------------------------
do
  local function get(t, k) return t[k] end
  local keys = {}
  for i = 1, 64 do keys[i] = "key" .. i end
  local t = {}
  for i = 1, 64 do t[keys[i]] = i end
  for _ = 1, 10 do
    for i = 1, 64 do check(get(t, keys[i]) == i, "tgetv str %d", i) end
    check(get(t, "absent") == nil, "absent no-mt")
  end
  t.key5 = nil
  check(get(t, "key5") == nil, "nil value")
  local fallback = setmetatable({ own = 1 }, { __index = { inherited = 2 } })
  local fnidx = setmetatable({}, { __index = function(_, k) return "idx:" .. k end })
  for _ = 1, N do
    check(get(fallback, "own") == 1, "own with mt")
    check(get(fallback, "inherited") == 2, "__index table")
    check(get(fallback, "missing") == nil, "__index table miss")
    check(get(fnidx, "q") == "idx:q", "__index function")
  end
  local ctor = { a = 1, b = 2, c = 3 }  -- template (possibly shaped) table
  for _ = 1, N do
    check(get(ctor, "b") == 2 and get(ctor, "z") == nil, "ctor table")
    check(get({ 10, 20 }, 2) == 20, "integer key still array path")
    check(get({ [1.5] = "f" }, 1.5) == "f", "float key")
    check(get({ [true] = "b" }, true) == "b", "boolean key")
  end
  local e = errmsg(get, nil, "k")
  check(e:find("attempt to index local 't' %(a nil value%)"), "tgetv nil: %s", e)
  local tags = { monster = true, insect = false }
  local function HasTag(self, tag) return self[tag] == true end
  for _ = 1, N do
    check(HasTag(tags, "monster") and not HasTag(tags, "insect") and not HasTag(tags, "x"), "HasTag")
  end
end

-- 6. Jump targets reset the carried `acc`; loop-carried slots stay exact. ---------------
do
  local a = { f = { g = 1 } }
  local b = { f = { g = 2 } }
  local function walk(n)
    local t, s = a, 0
    for i = 1, n do
      s = s + t.f.g          -- loop head: `t` comes from the back-edge, never the stale acc
      if i % 2 == 0 then t = a else t = b end
    end
    return s
  end
  for _ = 1, 20 do check(walk(100) == 1 + 99 * 1.5 + 0.5, "loop-carried chain") end
  local function branchy(x, t)
    local v
    if x then v = t.p else v = t.q end
    return v.r                 -- join point: TGETS rb is a merge of two paths
  end
  local T = { p = { r = "P" }, q = { r = "Q" } }
  for _ = 1, N do check(branchy(true, T) == "P" and branchy(false, T) == "Q", "join") end
end

-- 7. OSR exits from inside super-stencil sequences (debug hooks / errors in methods). --
do
  local C = {}
  C.__index = C
  function C:m(x) return self.k + x end
  local o = setmetatable({ k = 3 }, C)
  local function run(n) local s = 0 for i = 1, n do s = s + o:m(i) % 5 end return s end
  local want = run(200)
  for _ = 1, 10 do check(run(200) == want, "pre-hook") end
  local lines = 0
  debug.sethook(function() lines = lines + 1 end, "l")
  local got = run(200)
  debug.sethook()
  check(got == want and lines > 0, "under line hook (%d lines)", lines)
  for _ = 1, 10 do check(run(200) == want, "post-hook") end
  function C:m() error("boom") end
  local ok, e = pcall(run, 10)
  check(not ok and tostring(e):find("boom"), "error from method")
  function C:m(x) return self.k + x end
  check(run(200) == want, "recovered")
end

print("CONFORMANCE_MJIT_SUPERSTENCILS_OK")
