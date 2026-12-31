-- Regression test for GCtab.sj_fb_slot / GCfuncL.sj_tnew_slot / GCtab.colo
-- non-overlapping bitmasks, colocated shape/hash/array separation invariants,
-- and fast-path closure allocation profiler attribution (SJ_PROF_ALLOC_FUNC).

-- 1. SJ_TAB_UNMARKED_OOP (0x4000) + SJ_TAB_IS_TPL (0x8000) + SJ_TAB_FB_SLOT_MASK
--    (0x3fff) and GCfuncL.sj_tnew_slot (SJ_FUNC_TNEW_SHAPE_BIT = 0x8000).
do
  local Class = { base_val = 42, method = function(self, d) return (self.x or 0) + d end }
  Class.__index = Class

  -- Property-proxy metatable exercising SJ_TAB_PROP_PROXY_BIT + unmarked keys.
  local ProxyMT = {
    __index = function(t, k)
      return rawget(t, "_")[k]
    end,
    __newindex = function(t, k, v)
      rawget(t, "_")[k] = v
    end,
  }

  -- 1a. BC_TDUP template table cloned repeatedly, mutated with unmarked keys
  --     before attaching an OOP self-indexing metatable, and grown across rehash.
  local function make_from_tdup(i, grow)
    local t = { x = i, y = i * 2, tag = "tpl" }
    t.unmarked_before_mt = i + 7
    setmetatable(t, Class)
    if grow then
      t.k1 = 1; t.k2 = 2; t.k3 = 3; t.k4 = 4
      t.k5 = 5; t.k6 = 6; t.k7 = 7; t.k8 = 8
    end
    return t
  end

  -- 1b. TNEW(0,0) allocation site converging to shaped / skeleton-template
  --     allocation (populating GCfuncL.sj_tnew_slot), attaching OOP metatable,
  --     and forcing post-convergence growth + rehash voting.
  local function make_from_tnew_fb(i, extra)
    local t = {}
    t.x = i
    t.y = i + 1
    t.z = i + 2
    if extra then
      t.e1 = i; t.e2 = i; t.e3 = i; t.e4 = i
      t.e5 = i; t.e6 = i; t.e7 = i; t.e8 = i
      t.e9 = i; t.e10 = i
    end
    setmetatable(t, Class)
    return t
  end

  local function make_proxy(i)
    local p = setmetatable({ _ = { val = i } }, ProxyMT)
    p.extra = i * 3
    return p
  end

  local acc = 0
  local kept = {}
  for i = 1, 300 do
    local a = make_from_tdup(i, i % 5 == 0)
    local b = make_from_tnew_fb(i, i > 180 and (i % 3 == 0))
    local p = make_proxy(i)
    assert(a.base_val == 42 and a.unmarked_before_mt == i + 7)
    assert(a:method(5) == i + 5)
    assert(b.base_val == 42 and b:method(10) == i + 10)
    assert(b.absent_oop_field == nil)
    assert(p.val == i and p.extra == i * 3)
    acc = acc + a.y + b.z + p.extra
    if i % 19 == 0 then
      kept[#kept + 1] = a
      kept[#kept + 1] = b
      kept[#kept + 1] = p
      collectgarbage("step", 16)
    end
  end
  assert(acc == 300 * 301 + (300 * 301 / 2 + 600) + 3 * (300 * 301 / 2))
  collectgarbage("collect")
  for idx = 1, #kept, 3 do
    assert(kept[idx].base_val == 42)
    assert(kept[idx + 1].base_val == 42)
    assert(kept[idx + 2].val > 0)
  end
end

-- 2. GCtab.colo bitmask invariants across array-colo (1..16), hash-colo
--    (SJ_TAB_COLO_HASH | 1..6), shape-colo (SJ_TAB_COLO_SHAPE | 0..10),
--    and separated storage (SJ_TAB_COLO_SEP = 0x80) across minor & major GC.
do
  local function exercise_colo_transitions(round)
    local live = {}
    for i = 1, 220 do
      -- (a) Array-colocated table -> separated array growth -> shrink -> GC.
      local t_arr = { i, i + 1, i + 2, i + 3 }
      for k = 5, 28 do t_arr[k] = k + i end
      assert(#t_arr == 28 and t_arr[28] == 28 + i)
      for k = 4, 28 do t_arr[k] = nil end
      t_arr[5000] = i -- force rehash + separated array shrink back to slab size!
      assert(t_arr[1] == i and t_arr[3] == i + 2 and t_arr[5000] == i)

      -- (b) Hash-colocated table (hbits 1..6) -> reserved growth -> separate via
      --     array insertion + >64-key hash growth.
      local t_hcolo = { a = i, b = i + 1 }
      t_hcolo.c = i + 2
      t_hcolo.d = i + 3
      t_hcolo[1] = "sep_arr"
      if i % 11 == 0 then
        for k = 1, 80 do
          t_hcolo["hk_" .. k] = k
        end
        assert(t_hcolo.hk_80 == 80)
      end
      assert(t_hcolo.a == i and t_hcolo.d == i + 3 and t_hcolo[1] == "sep_arr")

      -- (c) Shaped colocated table -> capacity class growth (separates shape
      --     slots) -> unshape via hole+insert or integer key (sj_shape_restore).
      local t_shape = {}
      t_shape.s1 = i
      t_shape.s2 = i + 1
      if i > 20 then
        t_shape.s3 = i + 2
        t_shape.s4 = i + 3
        t_shape.s5 = i + 4
        if i % 4 == 0 then
          -- Delete + insert new key triggers unshape on colocated/separated shape!
          t_shape.s2 = nil
          t_shape.after_hole = i + 99
          assert(t_shape.s2 == nil and t_shape.after_hole == i + 99)
        elseif i % 4 == 1 then
          -- Integer key unshapes into mixed array + hash representation.
          t_shape[1] = i * 10
          assert(t_shape[1] == i * 10 and t_shape.s5 == i + 4)
        end
      end
      assert(t_shape.s1 == i)

      if i % 7 == 0 then
        live[#live + 1] = t_arr
        live[#live + 1] = t_hcolo
        live[#live + 1] = t_shape
      end
      if i % 23 == 0 then
        collectgarbage("step", 24)
      end
    end
    collectgarbage("step", 64)
    for idx = 1, #live do
      assert(type(live[idx]) == "table")
    end
    return #live + round
  end

  for r = 1, 6 do
    assert(exercise_colo_transitions(r) > r)
    if r % 2 == 0 then
      collectgarbage("collect")
    end
  end
  collectgarbage("collect")
end

-- 3. Fast-path closure allocation profiler attribution (sj_kern_fnew_imm ->
--    SJ_PROF_ALLOC_FUNC = "closure", never misattributed to "table") and
--    structural profiler stack walking across vararg + Lua caller frames.
if starvejit and starvejit.profiler then
  local prof = starvejit.profiler

  local function alloc_closures_inner(n, base)
    local last0, last1, last2
    for i = 1, n do
      local u1 = base + i
      local u2 = i * 2
      last0 = function(x) return x + 1 end
      last1 = function(x) return u1 + x end
      last2 = function(x) return u1 + u2 + x end
    end
    return last0(1) + last1(2) + last2(3)
  end

  local function vararg_caller(...)
    local n, base = ...
    return alloc_closures_inner(n, base)
  end

  -- Warm up JIT trace before arming the allocation sampler so no table
  -- allocations occur inside the sampled window.
  for w = 1, 10 do
    assert(vararg_caller(80, w) == 2 + (w + 80 + 2) + (w + 80 + 160 + 3))
  end

  prof.reset()
  assert(prof.start({
    alloc_bytes = 512,
    sample_us = 0,
    zones = false,
    vm = false,
    frames = false,
  }))
  local res = vararg_caller(4000, 10)
  local summary = prof.stop()
  prof.reset()

  assert(res == 2 + (10 + 4000 + 2) + (10 + 4000 + 8000 + 3))
  assert(type(summary) == "table" and type(summary.alloc) == "table")
  local by_type = summary.alloc.by_type
  assert(type(by_type) == "table", "missing summary.alloc.by_type")
  assert(by_type.closure and by_type.closure.samples > 0,
         "expected closure allocation samples > 0")
  local tab_samples = by_type.table and by_type.table.samples or 0
  assert(tab_samples == 0,
         "closure allocations misattributed to table: " .. tostring(tab_samples))
end

print("TAB_BITMASKS_AND_SLAB_INVARIANTS_OK")
