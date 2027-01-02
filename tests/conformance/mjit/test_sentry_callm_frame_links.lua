-- Regression tests for Track 2 (Carbon-VM-CVM-MJIT-Frames):
--   1. STARVEJIT-1GK: BC_CALLM / BC_CALLMT / BC_RETM / BC_TSETM + DST Class
--      mt.__call (PROTO_VARARG -> BC_VARG -> BC_CALLM) across Tier-0 CVM,
--      Tier-1 MJIT, Tier-2 Trace JIT, and FF/C callees with 0..N multres.
--   2. LJ_FR2 2-slot frame-link integrity across nested __call metamethods,
--      pcall/xpcall, tostring/__tostring (FFH_TAILCALL), stack growth at
--      maxstack boundaries, deep C-stack (>256 KiB) MJIT OSR fallback on
--      small-stack coroutines, and \x1bLuaQ bytecode round-trip (BC_FR2).
--   3. Coroutine yield/resume across BC_CALLM + __call + MJIT OSR exits.
--   4. STARVEJIT-1B6 / HC / HB: Workshop-3783409126 PaintSeasonSegments loop
--      (outer ipairs + inner while BC_LOOP/BC_ADDVN + Vector3.__mul metamethod
--      + upvalues + OSR/trace exits).

local unpack = unpack or table.unpack

-- Helper: DST-style Class constructor using mt.__call (PROTO_VARARG + BC_VARG + BC_CALLM)
local function make_dst_class_system()
  local ClassRegistry = {}
  local function Class(base, _ctor, props)
    local c = {}
    local c_inherited = {}
    if type(base) == "function" then
      _ctor = base
      base = nil
    elseif base then
      for k, v in pairs(base) do
        c[k] = v
        c_inherited[k] = v
      end
      c._base = base
    end
    c.__index = c
    local mt = {}
    mt.__call = function(class_tbl, ...)
      local obj = {}
      setmetatable(obj, c)
      if c._ctor then
        c._ctor(obj, ...)
      end
      return obj
    end
    c._ctor = _ctor
    c.is_a = function(self, klass)
      local m = getmetatable(self)
      while m do
        if m == klass then return true end
        m = m._base
      end
      return false
    end
    setmetatable(c, mt)
    ClassRegistry[c] = c_inherited
    return c
  end
  return Class
end

-- 1. DST Class mt.__call (BC_VARG + BC_CALLM) across Tier-0, Tier-1, Tier-2, FF/C
do
  local Class = make_dst_class_system()

  -- Subclass A: cold/uncompiled _ctor calling stdlib C functions + allocating strings
  local WidgetA = Class(function(self, name, ...)
    self.name = tostring(name or "default")
    self.extra = { ... }
    self.tag = string.rep(self.name, 3) .. ":" .. tostring(#self.extra)
  end)

  -- Subclass B: hot fixed-arg _ctor (promotes Tier-0 -> Tier-1 MJIT -> Tier-2 JFUNCF)
  local WidgetB = Class(WidgetA, function(self, a, b, c)
    WidgetA._ctor(self, "B", a, b, c)
    self.sum = (a or 0) + (b or 0) + (c or 0)
  end)

  -- Subclass C: vararg _ctor forwarding BC_VARG -> BC_CALLM -> unpack -> BC_CALLM
  local WidgetC = Class(WidgetA, function(self, ...)
    local packed = { ... }
    WidgetA._ctor(self, "C", unpack(packed))
    self.count = select("#", ...)
  end)

  -- Multi-return producer (0, 1, 2, 5, 40, 120 results)
  local function gen_n(n)
    if n == 0 then return end
    if n == 1 then return 11 end
    if n == 2 then return 11, 22 end
    local t = {}
    for i = 1, n do t[i] = i * 3 end
    return unpack(t)
  end

  for iter = 1, 180 do
    -- 0 args (MULTRES == 0 values -> mr == 1)
    local a0 = WidgetA(gen_n(0))
    assert(a0.name == "default" and #a0.extra == 0 and a0:is_a(WidgetA))

    -- 1, 2, 5, 40, 120 args via BC_CALLM into mt.__call -> BC_VARG -> BC_CALLM
    local a1 = WidgetA("one", gen_n(0))
    assert(a1.name == "one" and #a1.extra == 0)

    local a2 = WidgetA("two", gen_n(2))
    assert(a2.name == "two" and a2.extra[1] == 11 and a2.extra[2] == 22)

    local a40 = WidgetA("forty", gen_n(40))
    assert(a40.name == "forty" and #a40.extra == 40 and a40.extra[40] == 120)

    if iter % 15 == 0 then
      local a120 = WidgetA("big", gen_n(120))
      assert(a120.name == "big" and #a120.extra == 120 and a120.extra[120] == 360)
    end

    local b = WidgetB(gen_n(2))
    assert(b.sum == 33 and b:is_a(WidgetA) and b:is_a(WidgetB))

    local c0 = WidgetC(gen_n(0))
    assert(c0.count == 0 and #c0.extra == 0)

    local c5 = WidgetC(10, 20, gen_n(5))
    assert(c5.count == 7 and c5.extra[1] == 10 and c5.extra[7] == 15)
  end
end

-- 2. Direct Tier-1 LJ_TTAB.__call IC (fixed-arg & vararg) with 0..N args + BC_CALLM
do
  local fixed_hits = 0
  local fixed_mt = {
    __call = function(self, x, y, z)
      fixed_hits = fixed_hits + 1
      assert(type(self) == "table" and self.magic == 0x517)
      return self.bias + (x or 100) + (y or 200) + (z or 300)
    end
  }
  local callable_fixed = setmetatable({ magic = 0x517, bias = 7 }, fixed_mt)

  local function ret_zero() end
  local function ret_two() return 3, 4 end
  local function ret_three() return 3, 4, 5 end

  local function caller_fixed(mode)
    -- Keep a non-tail call so Tier-1 can take its fixed __call fast path.
    local result
    if mode == 0 then
      result = callable_fixed()
    elseif mode == 1 then
      result = callable_fixed(ret_zero())
    elseif mode == 2 then
      result = callable_fixed(ret_two())
    else
      result = callable_fixed(1, ret_three())
    end
    return result
  end

  for i = 1, 200 do
    assert(caller_fixed(0) == 607)
    assert(caller_fixed(1) == 607)
    assert(caller_fixed(2) == 314)
    assert(caller_fixed(3) == 15)
  end
  assert(fixed_hits == 800)

  local function padded(a, b, c, ...)
    return a, b, c, select("#", ...), ...
  end
  local function check_params(...)
    local a, b, c, n, x, y, z = padded(...)
    assert(a == select(1, ...) and b == select(2, ...) and c == select(3, ...))
    assert(n == math.max(0, select("#", ...) - 3))
    assert(x == select(4, ...) and y == select(5, ...) and z == select(6, ...))
  end
  for i = 1, 100 do
    check_params(i, false, 3, nil, i, nil)
    check_params(i, ret_zero())
    check_params(ret_zero())
  end
end

-- 3. Stack-boundary __call + pcall/xpcall + tostring/__tostring + BC_TSETM + GC
do
  -- Nested pcall -> __call -> pcall -> __call chains pushing across maxstack
  local leaf = setmetatable({ tag = "leaf" }, {
    __call = function(self, ...)
      local n = select("#", ...)
      local s = 0
      for i = 1, n do
        s = s + select(i, ...)
      end
      return self.tag, n, s
    end
  })

  local wrap1 = setmetatable({}, {
    __call = function(_, ...)
      return pcall(leaf, ...)
    end
  })

  local wrap2 = setmetatable({}, {
    __call = function(_, ...)
      return pcall(wrap1, ...)
    end
  })

  local function make_many(n)
    local t = {}
    for i = 1, n do t[i] = i end
    return unpack(t)
  end

  for i = 1, 120 do
    local n = (i % 65) -- 0..64 args sweeps right across initial 45-slot maxstack!
    local ok2, ok1, tag, cnt, sum = wrap2(make_many(n))
    assert(ok2 == true and ok1 == true and tag == "leaf")
    assert(cnt == n and sum == (n * (n + 1)) / 2)
  end

  -- Userdata takes the generic lj_meta_call path even with a hot __call.
  local proxy = newproxy(true)
  getmetatable(proxy).__call = function(self, ...)
    assert(self == proxy)
    return select("#", ...), ...
  end
  for _, n in ipairs({ 0, 1, 255, 256, 257, 1024 }) do
    local values = { proxy(make_many(n)) }
    assert(#values == n + 1 and values[1] == n)
    for i = 1, n do assert(values[i + 1] == i) end
  end

  -- BC_TSETM with large MULTRET + GC pressure (verifies live MULTRET slots above framesize!)
  local function multret_strings(n)
    local t = {}
    for i = 1, n do
      t[i] = string.format("slot_%d_%d", n, i)
    end
    return unpack(t)
  end

  local function build_tsetm_table(n)
    collectgarbage("step", 10)
    local tbl = { "head1", "head2", multret_strings(n) }
    return tbl
  end

  for i = 1, 100 do
    local n = 50 + (i % 40)
    local tbl = build_tsetm_table(n)
    assert(#tbl == n + 2)
    assert(tbl[1] == "head1" and tbl[2] == "head2")
    assert(tbl[3] == string.format("slot_%d_1", n))
    assert(tbl[n + 2] == string.format("slot_%d_%d", n, n))
  end

  -- tostring() FFH_TAILCALL on __tostring objects (including callable __tostring!)
  local ts_callable = setmetatable({ prefix = "TS" }, {
    __call = function(self, obj)
      return self.prefix .. ":" .. tostring(obj.v)
    end
  })
  local ts_mt = { __tostring = ts_callable }
  local function test_tostring_loop(n)
    local last
    for i = 1, n do
      last = tostring(setmetatable({ v = i }, ts_mt))
    end
    return last
  end
  assert(test_tostring_loop(150) == "TS:150")

  -- C -> Lua re-entry can grow the stack and unwind a nested protected call.
  -- Check both gsub results and a live caller local after returning to Lua.
  local function replace(i)
    local anchor = { i }
    local s, count = string.gsub("ab", ".", function(c)
      assert(select("#", make_many(2048)) == 2048)
      local ok, msg = pcall(error, "nested", 0)
      assert(not ok and msg == "nested")
      return c .. i
    end)
    assert(anchor[1] == i and count == 2 and s == "a" .. i .. "b" .. i)
  end
  for i = 1, 60 do replace(i) end

  -- An embedding can explicitly load FFI. Its C __call replaces its frame
  -- with a tail-call continuation before returning to the calling method.
  local ffi = package.loaded.ffi
  if ffi then
    local hits = 0
    local Box = ffi.metatype("struct { int x; }", {
      __call = function(self, v)
        hits = hits + 1
        return self.x + v, nil, v * 2
      end
    })
    local obj = Box(17)
    local call = debug.getmetatable(obj).__call
    local function invoke(i)
      local a, b, c = call(obj, i)
      assert(a == i + 17 and b == nil and c == i * 2)
      return select("#", call(obj, i))
    end
    for i = 1, 100 do assert(invoke(i) == 3) end
    assert(hits == 200)
  end
end

-- 4. Deep C-stack (>256 KiB) MJIT OSR fallback + small-stack coroutine entry
--    (regression test for nargs1=256u OOB L->top = base + 255 in mjit_h_growstack!)
do
  local function compiled_leaf(a, b, c)
    return (a or 1) + (b or 2) + (c or 3)
  end
  local function compiled_varg(a, ...)
    return (a or 10) + select("#", ...)
  end

  -- Warm both callees so sj_mjit_entry != NULL before entering them on a fresh
  -- 45-slot coroutine stack or deep >256 KiB native C stack!
  for i = 1, 120 do
    assert(compiled_leaf(i, 2) == i + 5)
    assert(compiled_varg(i, 1, 2, 3) == i + 3)
  end

  -- Fresh coroutines have stacksize ~45 (< 255); growing stack at entry must
  -- NEVER set L->top = base + 255 past L->stack + L->stacksize!
  for k = 1, 40 do
    local co = coroutine.create(function(x)
      local function pad_frame(p1, p2)
        local l01, l02, l03, l04, l05, l06, l07, l08, l09, l10 = 1,2,3,4,5,6,7,8,9,10
        local l11, l12, l13, l14, l15, l16, l17, l18, l19, l20 = 1,2,3,4,5,6,7,8,9,10
        local l21, l22, l23, l24, l25, l26, l27, l28, l29, l30 = 1,2,3,4,5,6,7,8,9,10
        local l31, l32, l33, l34, l35, l36, l37, l38, l39, l40 = 1,2,3,4,5,6,7,8,9,10
        return (p1 or 0) + (p2 or 0) + l01 + l10 + l20 + l30 + l40
      end
      for j = 1, 60 do pad_frame(j) end
      return compiled_leaf(x) + compiled_varg(x, "a", "b") + pad_frame(x, 1)
    end)
    local ok, res = coroutine.resume(co, k)
    assert(ok and res == (k + 5) + (k + 2) + (k + 1 + 41), "coro growstack: " .. tostring(res))
  end

  -- Deep recursion (>3500 frames -> crosses 256 KiB C-stack cap in mjit_h_growstack
  -- AND exercises Tier-1 -> Tier-0 OSR fallback + compiled_leaf / compiled_varg!)
  local function deep_recur(n, acc)
    if n <= 0 then
      return acc + compiled_leaf(10) + compiled_varg(20, 1, 2)
    end
    local r = deep_recur(n - 1, acc + 1)
    return r
  end
  local ok_d, res_d = pcall(deep_recur, 3500, 0)
  assert(ok_d and res_d == 3500 + 15 + 22, "deep_recur failed: " .. tostring(res_d))

  -- Keep FRAME_VARG active when the native stack limit forces a prologue
  -- exit. Only the three fixed slots are above the prepared frame link.
  local function deep_varg(n, x, y, ...)
    if n == 0 then return x, y, select("#", ...), ... end
    local r, s, count, a, b, c = deep_varg(n - 1, x + 1, nil, n, nil, false)
    return r, s, count, a, b, c
  end
  local x, y, count, a, b, c = deep_varg(3600, 0)
  assert(x == 3600 and y == nil and count == 3 and a == 1 and b == nil and c == false)
end

-- 5. Coroutine yield / resume across BC_CALLM + __call + BC_RETM + MJIT OSR exits
do
  local yielder = setmetatable({ scale = 10 }, {
    __call = function(self, ...)
      local a, b, c = coroutine.yield(self.scale, ...)
      return a + self.scale, b, c
    end
  })

  local function varg_forwarder(...)
    return yielder(...)
  end

  local function coro_driver(...)
    local acc = 0
    for i = 1, 60 do
      local x, y, z = varg_forwarder(i, ...)
      acc = acc + x + (y or 0) + (z or 0)
    end
    return acc
  end

  for run = 1, 20 do
    local co = coroutine.create(coro_driver)
    local ok, s, i0, e1, e2 = coroutine.resume(co, 100, 200)
    local step = 0
    while coroutine.status(co) == "suspended" do
      step = step + 1
      assert(ok and s == 10 and i0 == step and e1 == 100 and e2 == 200)
      ok, s, i0, e1, e2 = coroutine.resume(co, step * 2, 3, 4)
    end
    assert(ok and step == 60)
    -- Each step adds (step*2 + 10) + 3 + 4 = step*2 + 17; sum_{1..60}(2k + 17) = 3660 + 1020 = 4680
    assert(s == 4680, "unexpected coro acc: " .. tostring(s))
  end
end

-- 6. \x1bLuaQ / string.dump round-trip of BC_CALLM / BC_CALLMT / BC_RETM / BC_TSETM
do
  local function proto_callm_retm_suite(...)
    local function tail_target(a, ...)
      return a * 2, ...
    end
    local function do_callmt(...)
      return tail_target(...)
    end
    local t = { 99, do_callmt(...) }
    return t[1], t[2], do_callmt(...)
  end

  local dumped = string.dump(proto_callm_retm_suite)
  local loaded = assert(loadstring(dumped))

  for i = 1, 150 do
    local r1, r2, r3, r4, r5 = loaded(i, "x", i + 1)
    assert(r1 == 99 and r2 == i * 2 and r3 == i * 2 and r4 == "x" and r5 == i + 1)
  end
end

-- 7. STARVEJIT-1B6 / HC / HB: Workshop-3783409126 PaintSeasonSegments exact loop
--    (outer ipairs + inner while BC_LOOP/BC_ADDVN + Vector3.__mul + OSR/trace exit)
do
  local Vec3MT = {}
  Vec3MT.__index = Vec3MT
  local function Vector3(x, y, z)
    return setmetatable({ x = x or 0, y = y or 0, z = z or 0 }, Vec3MT)
  end
  Vec3MT.__mul = function(a, b)
    if type(b) == "number" then
      return Vector3(a.x * b, a.y * b, a.z * b)
    end
    return Vector3(a * b.x, a * b.y, a * b.z)
  end

  local COLOURS = {
    autumn = Vector3(205 / 255, 79 / 255, 57 / 255),
    winter = Vector3(149 / 255, 191 / 255, 242 / 255),
    spring = Vector3(168 / 255, 204 / 255, 118 / 255),
    summer = Vector3(242 / 255, 212 / 255, 99 / 255),
  }
  local DARKEN_PERCENT = 0.85

  local segs = {}
  for i = 1, 32 do
    segs[i] = {
      r = 0, g = 0, b = 0,
      SetTint = function(self, r, g, b, a)
        self.r, self.g, self.b, self.a = r, g, b, a
      end
    }
  end
  local widget = { _segs = segs }

  -- Exact structure of PaintSeasonSegments in workshop-3783409126/scripts/widgets/seasonclock.lua
  local function PaintSeasonSegments(lengths, segs_per_season)
    local season_order = { "autumn", "winter", "spring", "summer" }
    local active = {}
    for _, name in ipairs(season_order) do
      if (lengths[name] or 0) > 0 then
        table.insert(active, name)
      end
    end
    if #active == 0 then return 0 end

    local season_index = 1
    local acc = segs_per_season[active[1]] or 0
    local dark = true
    local updates = 0

    for i, seg in ipairs(widget._segs) do
      while i > acc and season_index < #active do
        season_index = season_index + 1
        acc = acc + (segs_per_season[active[season_index]] or 0)
        dark = not dark
      end
      local season_name = active[season_index]
      local color = COLOURS[season_name]
      if color then
        if dark then
          color = color * DARKEN_PERCENT
        end
        seg:SetTint(color.x, color.y, color.z, 1)
        updates = updates + 1
      end
    end
    return updates
  end

  local lengths_a = { autumn = 20, winter = 15, spring = 20, summer = 15 }
  local sps_a = { autumn = 9, winter = 7, spring = 9, summer = 7 }
  local lengths_b = { autumn = 0, winter = 30, spring = 0, summer = 40 }
  local sps_b = { autumn = 0, winter = 14, spring = 0, summer = 18 }
  -- Also test 0-seg corner case where inner `while` spins across multiple seasons at i=1!
  local lengths_c = { autumn = 1, winter = 1, spring = 1, summer = 67 }
  local sps_c = { autumn = 0, winter = 0, spring = 0, summer = 32 }

  for iter = 1, 250 do
    assert(PaintSeasonSegments(lengths_a, sps_a) == 32)
    assert(PaintSeasonSegments(lengths_b, sps_b) == 32)
    assert(PaintSeasonSegments(lengths_c, sps_c) == 32)
  end
  assert(math.abs(segs[32].r - COLOURS.summer.x) < 1e-9)
end

print("SENTRY_CALLM_FRAME_LINKS_OK")
